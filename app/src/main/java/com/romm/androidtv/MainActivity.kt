// Pre-existing: Fragment version is below 1.3.0 but ActivityResult API works at runtime.
@file:Suppress("InvalidFragmentVersionForActivityResult")

package com.romm.androidtv

import android.hardware.input.InputManager
import androidx.lifecycle.Lifecycle
import androidx.lifecycle.LifecycleEventObserver
import android.content.Intent
import android.content.pm.PackageManager
import android.os.Bundle
import java.util.Locale
import android.util.Log
import android.view.InputDevice
import android.view.KeyEvent
import android.view.MotionEvent
import android.view.View
import android.view.WindowManager
import android.webkit.WebView
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.activity.enableEdgeToEdge
import androidx.activity.OnBackPressedCallback
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.focusable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.*
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusRequester
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.material3.*
import androidx.compose.runtime.*
import androidx.compose.animation.core.Animatable
import androidx.compose.animation.core.tween
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.input.key.*
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalFocusManager
import androidx.compose.ui.res.stringResource
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.input.PasswordVisualTransformation
import androidx.compose.ui.unit.dp
import androidx.compose.ui.viewinterop.AndroidView
import androidx.lifecycle.lifecycleScope
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.flow.MutableStateFlow
import com.romm.androidtv.auth.AuthRepository
import com.romm.androidtv.auth.SessionStore
import com.romm.androidtv.auth.TokenRecheckResult
import com.romm.androidtv.onboarding.OnboardingEffect
import com.romm.androidtv.onboarding.OnboardingRoutingPolicy
import com.romm.androidtv.onboarding.OnboardingStep
import com.romm.androidtv.onboarding.OnboardingViewModel
import com.romm.androidtv.onboarding.OnboardingViewModelFactory
import com.romm.androidtv.onboarding.ui.OnboardingScreen
import com.romm.androidtv.romm.ClientTokenStore
import com.romm.androidtv.cache.CacheDatabase
import com.romm.androidtv.cache.ContentCache
import com.romm.androidtv.config.SettingsRepository
import com.romm.androidtv.controller.capture.ControllerBindingCaptureCoordinator
import com.romm.androidtv.controller.ControllerAssignmentStore
import com.romm.androidtv.controller.config.ControllerConfigDatabase
import com.romm.androidtv.controller.config.ControllerConfigRepository
import com.romm.androidtv.controller.config.CoreControllerProfiles
import com.romm.androidtv.controller.config.RoomControllerConfigRepository
import com.romm.androidtv.controller.model.*
import com.romm.androidtv.controller.router.ControllerEventRouter
import com.romm.androidtv.controller.ui.ControllerConfigScreen
import com.romm.androidtv.controller.ui.ControllerConsoleListScreen
import com.romm.androidtv.controller.ui.ControllerSettingsViewModel
import com.romm.androidtv.emulation.model.CandidateExtras
import com.romm.androidtv.emulation.model.CandidateSaveMetadata
import com.romm.androidtv.emulation.model.DescriptorState
import com.romm.androidtv.emulation.model.EmulationResult
import com.romm.androidtv.emulation.model.EmulationResultHandler
import com.romm.androidtv.emulation.model.LaunchSessionJournal
import com.romm.androidtv.emulation.model.SaveLaunchOrchestrator
import com.romm.androidtv.emulation.model.SessionDescriptorPatch
import com.romm.androidtv.emulation.model.SavePathPolicy
import com.romm.androidtv.gamepad.GamepadInjectionBridge
import com.romm.androidtv.gamepad.GamepadInjectionDiagnostics
import com.romm.androidtv.model.*
import com.romm.androidtv.library.ui.tvButtonFocus
import com.romm.androidtv.library.ui.applyTheme
import com.romm.androidtv.network.*
import com.romm.androidtv.romm.DeviceRepositoryImpl
import com.romm.androidtv.romm.RomRepositoryImpl
import com.romm.androidtv.romm.StagingOutcome
import com.romm.androidtv.romm.StagingOutcomeMessage
import com.romm.androidtv.romm.save.ConflictChoice
import com.romm.androidtv.romm.save.FileSaveContentStore
import com.romm.androidtv.romm.save.GameLaunchRecorder
import com.romm.androidtv.romm.save.ResolveConflictRequest
import com.romm.androidtv.romm.save.SaveSyncCoordinator
import com.romm.androidtv.romm.save.SaveSyncCoordinatorImpl
import com.romm.androidtv.romm.save.findSaveReplicaByScope
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlinx.coroutines.withContext

/**
 * Reusable modifier: fires [onSelect] on DPAD_CENTER / Enter / NumpadEnter KeyDown,
 * with repeat-event suppression. Returns true to prevent downstream handlers
 * (avoids double-activation with Material3 semantic onClick).
 */
fun Modifier.tvSelect(onSelect: () -> Unit): Modifier = onKeyEvent { event ->
    if (event.type == KeyEventType.KeyDown && event.nativeKeyEvent.repeatCount > 0) {
        // Suppress repeats from long-press
        true
    } else if (event.type == KeyEventType.KeyDown &&
        (event.key == Key.Enter ||
         event.nativeKeyEvent.keyCode == android.view.KeyEvent.KEYCODE_DPAD_CENTER)) {
        onSelect()
        true
    } else {
        false
    }
}

/**
 * TV-launchable Activity with deterministic D-pad focus.
 *
 * Startup flow (Phase 5a):
 * 1. A root AppMode gate runs synchronously before the first composition. When a coherent
 *    session record, a matching durable client token, and the active profile origin all agree,
 *    the app boots straight into Native Library (AppMode.MAIN). Otherwise it boots into the
 *    first-run onboarding flow (AppMode.ONBOARDING).
 * 2. Onboarding completes when a durable token is created and verified; the app then switches
 *    to AppMode.MAIN and renders Native Library (currentScreen = NATIVE_HOME). The user can
 *    never navigate Back into onboarding afterwards.
 * 3. Library ViewModels (HomeViewModel, etc.) are constructed ONLY inside the MAIN branch, so
 *    onboarding never issues unauthorized library requests.
 */
@OptIn(androidx.compose.material3.ExperimentalMaterial3Api::class)
class MainActivity : ComponentActivity() {

    private enum class Screen {
        NATIVE_HOME, NATIVE_PLATFORMS, NATIVE_COLLECTIONS, NATIVE_DOWNLOADED, NATIVE_SEARCH,
        NATIVE_SETTINGS, NATIVE_PLATFORM_DETAIL, NATIVE_COLLECTION_DETAIL, NATIVE_GAME_DETAIL,
        NATIVE_CONFLICT, NATIVE_QUARANTINE, NATIVE_SAVE_PICKER, NATIVE_VERSION_PICKER, NATIVE_BIOS_CONFIGURATION,
        NATIVE_CONTROLLER_LIST, NATIVE_CONTROLLER_CONFIG, NATIVE_STREAM_PAUSE_SHORTCUT,
        NATIVE_TOUCH_CONTROLLER_LIST, NATIVE_TOUCH_CONTROLLER_EDITOR,
        NATIVE_SCREENSHOT_VIEWER
    }

    private var currentScreen by mutableStateOf(Screen.NATIVE_HOME)

    /**
     * Root launch mode (Phase 5a): ONBOARDING renders the first-run flow; MAIN renders the
     * native library. Selected SYNCHRONOUSLY in onCreate before setContent so onboarding never
     * flashes Home or constructs library ViewModels (spec sections 2.2, 5.1).
     */
    private var appMode by mutableStateOf(OnboardingRoutingPolicy.AppMode.MAIN)

    /**
     * Bumped each time the app (re)enters onboarding so a fresh [OnboardingViewModel] is
     * created per session (keyed by this value). A completed instance is never reused —
     * e.g. after Settings invalidates the session and routes back to onboarding.
     */
    private var onboardingSessionId by mutableStateOf(0)

    /** The currently-active onboarding ViewModel, used for Activity-level Back dispatch. */
    private var activeOnboardingViewModel: OnboardingViewModel? = null

    /**
     * Desired first step + username prefill for the NEXT onboarding session (Phase 5a).
     * Fresh installs default to WELCOME/""; Settings invalidation requests SERVER; a
     * definitively-invalid bearer token requests CREDENTIALS with the known username.
     */
    private var onboardingStartStep by mutableStateOf(OnboardingStep.WELCOME)
    private var onboardingStartUsername by mutableStateOf("")

    // Selected core for the Phase 6 controller-configuration flow (CONTROLLER_SETTINGS.md §7).
    private var selectedControllerCoreId by mutableStateOf<String?>(null)

    // Selection state for the Phase 2 detail screens (UI_REFACTOR.md section 7). `gameDetailParent`
    // remembers which screen opened the game detail screen, so Back returns to the grid/shelf that
    // was actually showing (Home, a platform detail grid, or a collection detail grid) rather than
    // always Home.
    private var selectedPlatformId by mutableStateOf<Long?>(null)
    private var selectedCollectionId by mutableStateOf<Long?>(null)
    private var selectedRomId by mutableStateOf<Long?>(null)
    private var gameDetailParent by mutableStateOf(Screen.NATIVE_HOME)
    private var gameDetailOriginRomId by mutableStateOf<Long?>(null)
    private var gameDetailHomeShelf by mutableStateOf<com.romm.androidtv.library.ui.HomeShelf?>(null)
    private var gameDetailHomeShelfViewport by mutableStateOf<com.romm.androidtv.library.ui.HomeShelfViewport?>(null)
    private var pendingGameCardFocusId by mutableStateOf<Long?>(null)
    // Selection state for the full-screen screenshot viewer, opened from the game detail
    // screen's screenshot shelf. Always returns to NATIVE_GAME_DETAIL on Back.
    private var selectedScreenshotUrls by mutableStateOf<List<String>>(emptyList())
    private var selectedScreenshotIndex by mutableStateOf(0)
    private var requiredBiosState by mutableStateOf<com.romm.androidtv.library.ui.RequiredBiosState>(
        com.romm.androidtv.library.ui.RequiredBiosState.Checking,
    )
    private enum class BiosSystem { SEGA_CD, PLAYSTATION }
    private var selectedBiosSystem by mutableStateOf(BiosSystem.SEGA_CD)

    /**
     * Bumped once per successfully-processed EmulationActivity result so the Native Library
     * home screen's Continue Playing section refreshes immediately after exiting a game,
     * instead of only on the next cold app start. Observed by a `LaunchedEffect` alongside
     * `HomeViewModel`'s creation (see `NATIVE_HOME` composable branch).
     */
    private var continuePlayingRefreshTick by mutableStateOf(0)
    private var cacheRefreshTick by mutableStateOf(0)

    /** Re-fetches any library view model that survived a pre-login navigation session. */
    private val libraryRefreshEvents = MutableSharedFlow<Unit>(extraBufferCapacity = 1)
    private val serverReachable = MutableStateFlow(true)

    // Pre-launch save sync overlay state (conflict/quarantine). Scoped to a single ROM/session;
    // survives recomposition because it lives on the Activity, not inside remember().
    private var preLaunchState by mutableStateOf<com.romm.androidtv.library.ui.SavePreLaunchState?>(null)

    // Set when pre-launch preparation reports Ready. Rather than launching EmulationActivity
    // immediately, we hold the launch params here so the Compose overlay can animate a fade-to-black
    // first; once the fade completes the overlay performs the launch and clears this state.
    /** The launch started by Play, up to the point where the game is in place. */
    private var stagingJob: Job? = null
    private var pendingNativeLaunch by mutableStateOf<com.romm.androidtv.emulation.model.PendingNativeLaunch?>(null)

    // Native save-picker ("Choose Save") state. `savePickerStagedOutcome` holds the ROM already
    // staged while the list loads, so selecting an entry can adopt+launch without re-staging.
    private var savePickerState by mutableStateOf<com.romm.androidtv.library.ui.SavePickerState?>(null)
    private var chosenStreamChoices by mutableStateOf<Map<Long, com.romm.androidtv.romm.StreamResumeChoice>>(emptyMap())
    private var savePickerStagedOutcome by mutableStateOf<com.romm.androidtv.romm.StagingOutcome.Success?>(null)

    // RomM 5.1+ / 5.4+ remote container streaming config cached per origin.
    private var streamingConfig by mutableStateOf<com.romm.androidtv.romm.StreamingConfig?>(null)
    private var streamingConfigOrigin: String? = null
    private var joinableSessions by mutableStateOf<List<com.romm.androidtv.romm.JoinableStreamSession>>(emptyList())
    private val streamingConfigFlow = kotlinx.coroutines.flow.MutableStateFlow<com.romm.androidtv.romm.StreamingConfig?>(null)
    private val streamablePlatformSlugsFlow: kotlinx.coroutines.flow.Flow<Set<String>> by lazy {
        kotlinx.coroutines.flow.combine(
            settingsRepository.showStreamableGamesFlow,
            streamingConfigFlow,
        ) { showStreamable, config ->
            if (!showStreamable || config == null || !config.enabled) {
                emptySet()
            } else {
                config.containers.map { it.platform.lowercase() }.toSet()
            }
        }
    }

    private fun currentStreamablePlatformSlugs(): Set<String> {
        if (!settingsRepository.showStreamableGames()) return emptySet()
        val config = streamingConfig ?: return emptySet()
        if (!config.enabled) return emptySet()
        return config.containers.map { it.platform.lowercase() }.toSet()
    }

    // Native version-picker ("Choose Version") state — lists sibling roms (multi-disc/region/
    // revision variants of the same game) and lets the user switch the game detail screen to a
    // specific one, mirroring the save-picker's UX. Unlike the save picker, no staging happens
    // and there is no auto-launch: picking a version just re-scopes the detail screen to that
    // rom ID so the user presses Play there when ready.
    private var versionPickerState by mutableStateOf<com.romm.androidtv.library.ui.VersionPickerState?>(null)

    @Volatile
    private var authResult: AuthFlowResult? = null

    @Volatile
    private var verifiedUser: VerifiedUser? = null

    // OkHttp client — lazily initialized
    private val okHttpClient by lazy { RommOkHttpClient.build() }

    // Persisted server profile — falls back to the compiled-in BuildConfig origin
    // until a settings UI exists to override it (LIBRETRO_REFACTOR.md section 5).
    private val settingsRepository: SettingsRepository by lazy {
        SettingsRepository(
            getSharedPreferences(SettingsRepository.PREFS_NAME, MODE_PRIVATE),
            defaultOrigin = BuildConfig.ROMM_ORIGIN
        )
    }

    private val touchLayoutRepository by lazy {
        com.romm.androidtv.emulation.touch.TouchLayoutRepository(
            getSharedPreferences(SettingsRepository.PREFS_NAME, MODE_PRIVATE),
        )
    }

    // Durable session record, independent of the WebView cookie jar.
    private val sessionStore: SessionStore by lazy {
        SessionStore(getSharedPreferences(SessionStore.PREFS_NAME, MODE_PRIVATE))
    }

    // Durable, encrypted bearer-client token store (origin + username scoped).
    private val clientTokenStore: com.romm.androidtv.romm.ClientTokenStore by lazy {
        com.romm.androidtv.romm.ClientTokenStore(this)
    }

    private val nativeOkHttpClient by lazy {
        buildBearerAuthClient(clientTokenStore)
    }

    private val deviceIdentityStore: com.romm.androidtv.romm.DeviceIdentityStore by lazy {
        com.romm.androidtv.romm.DeviceIdentityStore(
            getSharedPreferences(com.romm.androidtv.romm.DeviceIdentityStore.PREFS_NAME, MODE_PRIVATE),
        )
    }

    // Auth repository — owns login/session-verification/cookie-sync network calls so
    // MainActivity coordinates navigation rather than owning network internals.
    private val authRepository: AuthRepository by lazy {
        AuthRepository(
            okHttpClient,
            AndroidSessionCookieSync(RommOkHttpClient.cookieSyncJar),
            AndroidSessionStorage(sessionStore),
            clientTokenStore,
        )
    }

    private val qrLoginRepository: com.romm.androidtv.auth.QrLoginRepository by lazy {
        val deviceName = listOf(android.os.Build.MANUFACTURER, android.os.Build.MODEL)
            .filter { it.isNotBlank() }
            .joinToString(" ")
            .ifBlank { "Android TV" }
        com.romm.androidtv.auth.QrLoginRepository(
            client = okHttpClient,
            sessionStore = AndroidSessionStorage(sessionStore),
            tokenStorage = clientTokenStore,
            identityStore = AndroidDeviceIdentityStorage(deviceIdentityStore),
            deviceName = deviceName,
            platform = "android",
            clientVersion = BuildConfig.VERSION_NAME,
        )
    }

    // Phase 3/4 native content pipeline — quota-limited, identity-keyed cache of
    // downloaded ROM/firmware content, and the repository that stages one ROM
    // for native launch through it (LIBRETRO_REFACTOR.md sections 6 and 10).
    // This all runs in the main process, never in :emulation (architectural
    // rule: "the emulation process does not make network requests").
    private val contentCache: ContentCache by lazy {
        ContentCache(filesDir.resolve("content_cache"), CacheDatabase(filesDir.resolve("content_cache/index.json")))
    }
    private val romRepository: RomRepositoryImpl by lazy {
        RomRepositoryImpl(
            nativeOkHttpClient,
            sessionStore,
            contentCache,
            verifySha1OnLaunch = { settingsRepository.verifySha1OnLaunch() },
        )
    }
    private val downloadQueue: com.romm.androidtv.library.RomDownloadQueue by lazy {
        com.romm.androidtv.library.RomDownloadQueue(
            scope = lifecycleScope,
            downloader = { romId, onProgress ->
                when (val outcome = romRepository.downloadForOffline(romId, onProgress)) {
                    is com.romm.androidtv.romm.StagingOutcome.Success ->
                        com.romm.androidtv.library.RomDownloadOutcome.Downloaded
                    com.romm.androidtv.romm.StagingOutcome.Cancelled ->
                        com.romm.androidtv.library.RomDownloadOutcome.Cancelled
                    else ->
                        com.romm.androidtv.library.RomDownloadOutcome.Failed(
                            StagingOutcomeMessage.toUserMessage(outcome),
                        )
                }
            },
            onRomDownloaded = {
                runOnUiThread { cacheRefreshTick++ }
            },
        )
    }
    private val firmwareRepository by lazy {
        com.romm.androidtv.romm.FirmwareRepositoryImpl(nativeOkHttpClient, sessionStore, contentCache)
    }
    private val segaCdBiosManager by lazy {
        com.romm.androidtv.romm.SegaCdBiosManager(firmwareRepository, settingsRepository)
    }
    private val psxBiosManager by lazy {
        com.romm.androidtv.romm.PsxBiosManager(firmwareRepository, settingsRepository)
    }

    // Native browsing UI (UI_REFACTOR.md) — independent of romRepository, which is
    // scoped to single-ROM launch/staging, not list browsing.
    private val libraryRepository: com.romm.androidtv.library.LibraryRepository by lazy {
        com.romm.androidtv.library.LibraryRepositoryImpl(
            nativeOkHttpClient,
            originProvider = { currentOrigin },
            usernameProvider = { sessionStore.coherentRecord(currentOrigin)?.username },
        )
    }

    /** The currently configured RomM origin: persisted override, or the BuildConfig default. */
    private val currentOrigin: String
        get() = settingsRepository.currentProfile().origin

    private fun cachedRomDetail(romId: Long): com.romm.androidtv.library.RomDetail? {
        val cached = contentCache.findValidRom(romId) ?: return null
        if (cached.platformSlug.isBlank() || cached.fileName.isBlank()) return null
        return com.romm.androidtv.library.RomDetail(
            id = romId,
            title = cached.title.ifBlank { cached.fileName.substringBeforeLast('.') },
            platformDisplayName = cached.platformDisplayName.ifBlank { cached.platformSlug },
            platformSlug = cached.platformSlug,
            summary = null,
            coverUrl = cached.coverUrl,
            screenshotUrls = emptyList(),
            genres = emptyList(),
            companies = emptyList(),
            gameModes = emptyList(),
            playerCount = null,
            firstReleaseDateEpochMillis = null,
            averageRating = null,
            regions = emptyList(),
            languages = emptyList(),
            fileSizeBytes = cached.sizeBytes,
            lastPlayedIso = null,
            nowPlaying = false,
            fileName = cached.fileName.substringBeforeLast('.'),
        )
    }

    // Controller event router — captures, maps, and produces StateFlow snapshots
    private val controllerRouter: ControllerEventRouter by lazy {
        ControllerEventRouter()
    }
    private val controllerAssignmentStore: ControllerAssignmentStore by lazy {
        ControllerAssignmentStore(
            getSharedPreferences(ControllerAssignmentStore.PREFS_NAME, MODE_PRIVATE),
        )
    }

    /**
     * Phase 4 capture coordinator. Intercepts raw input before normal routing
     * only while a capture is active; returns null when Idle so the existing
     * per-screen routing below is completely unaffected. Registered as an extra
     * InputDeviceListener so physical disconnects cancel an in-progress capture.
     */
    private val captureCoordinator: ControllerBindingCaptureCoordinator by lazy {
        ControllerBindingCaptureCoordinator(lifecycleScope)
    }

    // Reads the persisted per-core controller config overrides (Phase 3). Uses the shared
    // ControllerConfigDatabase (multi-instance invalidation) so this main process observes
    // the same rows the :emulation process writes.
    private val controllerConfigRepository: ControllerConfigRepository by lazy {
        RoomControllerConfigRepository.create(ControllerConfigDatabase.database(applicationContext))
    }

    // Gamepad injection diagnostics — shared observable state
    private val gamepadDiagnostics: GamepadInjectionDiagnostics by lazy {
        GamepadInjectionDiagnostics()
    }

    // Gamepad injection bridge — injects document-start script and pushes state
    private val gamepadBridge: GamepadInjectionBridge by lazy {
        GamepadInjectionBridge(gamepadDiagnostics)
    }

    // Phase B: SaveSyncCoordinator for pre-launch negotiation and post-play finalization.
    // Exposed as the interface type; implementation details (DAOs, stores) remain internal.
    // Uses a cookie-free bearer-authenticated client backed by encrypted ClientTokenStore,
    // matching RommWorkerFactory's durable credential rule.
    private val saveSyncCoordinator: SaveSyncCoordinator by lazy {
        val db = com.romm.androidtv.RommApplication.database(this)
        val tokenStore = clientTokenStore
        val bearerClient = buildBearerAuthClient(tokenStore)
        val devicePrefs = getSharedPreferences(com.romm.androidtv.romm.DeviceIdentityStore.PREFS_NAME, MODE_PRIVATE)
        SaveSyncCoordinatorImpl(
            client = bearerClient,
            sessionStore = sessionStore,
            deviceRepository = DeviceRepositoryImpl(
                bearerClient,
                AndroidDeviceIdentityStorage(com.romm.androidtv.romm.DeviceIdentityStore(devicePrefs)),
            ),
            saveReplicaDao = db.saveReplicaDao(),
            pendingOperationDao = db.pendingOperationDao(),
            saveContentStore = FileSaveContentStore(filesDir),
            onOperationQueued = { com.romm.androidtv.sync.SaveUploadEnqueueHelper.enqueue(applicationContext) },
            onPostPlayOperationQueued = {
                try {
                    when (
                        com.romm.androidtv.sync.SaveUploadDrainCoordinator.drain(
                            postPlaySaveUploadExecutor,
                        )
                    ) {
                        is com.romm.androidtv.romm.save.SaveUploadExecutor.DrainResult.Complete -> Unit
                        is com.romm.androidtv.romm.save.SaveUploadExecutor.DrainResult.Retry ->
                            com.romm.androidtv.sync.SaveUploadEnqueueHelper.enqueue(applicationContext)
                    }
                } catch (e: Exception) {
                    Log.w(TAG, "Immediate post-play save upload failed; scheduling retry", e)
                    com.romm.androidtv.sync.SaveUploadEnqueueHelper.enqueue(applicationContext)
                }
            },
            shouldAutoclean = { settingsRepository.autocleanSavesOnUpload() },
        )
    }

    private val postPlaySaveUploadExecutor by lazy {
        com.romm.androidtv.sync.RommWorkerFactory.buildProductionExecutor(applicationContext)
    }

    /**
     * Builds a cookie-free, bearer-authenticated OkHttp client backed by [ClientTokenStore].
     * Used exclusively for foreground device registration and save-sync write operations.
     * Never imports WebView cookies — follows the durable credential rule from RommWorkerFactory.
     *
     * The same-origin target is resolved PER REQUEST from the current profile origin (and the
     * token from the current session), so this cached client safely adapts when the app
     * reconnects to a different origin in-process — e.g. after "restore to defaults" followed
     * by logging into another instance — instead of remaining pinned to the first origin it
     * saw. When there is no valid profile origin the interceptor attaches no credential.
     */
    private fun buildBearerAuthClient(tokenStore: com.romm.androidtv.romm.ClientTokenStore): okhttp3.OkHttpClient {
        return RommOkHttpClient.nativeClient(
            originProvider = {
                RommServerAddress.parseAndNormalize(currentOrigin) as? ServerAddressResult.Valid
            },
            tokenProvider = {
                sessionStore.current()?.let { s ->
                    tokenStore.getToken(s.origin, s.username ?: "")?.raw
                }
            },
        )
    }

    // Phase B: Orchestrates pre-launch save-sync preparation. Eliminates duplicated
    // sync-outcome handling between debug and native-library flows.
    private val saveLaunchOrchestrator: SaveLaunchOrchestrator by lazy {
        SaveLaunchOrchestrator(saveSyncCoordinator)
    }

    private val gameLaunchRecorder: GameLaunchRecorder by lazy {
        GameLaunchRecorder(saveSyncCoordinator::recordPlaySession)
    }

    // Phase B: Handles EmulationActivity results and journal-based recovery with
    // per-session serialization and thread-safe candidate metadata caching.
    private val emulationResultHandler: EmulationResultHandler by lazy {
        EmulationResultHandler(
            coordinator = saveSyncCoordinator,
            sessionStore = sessionStore,
            lifecycleScope = lifecycleScope,
            filesDir = filesDir,
        )
    }

    // Phase B: ActivityResultLauncher for EmulationActivity result.
    private lateinit var emulationLauncher: androidx.activity.result.ActivityResultLauncher<Intent>

    companion object {
        private const val TAG = "RomMMainActivity"
        /** Stable tag for all auth-loop boundary diagnostics (logcat -s RommAuthDx). */
        private const val DIAG_TAG = "RommAuthDx"
        /** Duration of the fade-to-black transition before EmulationActivity launches. */
        private const val LAUNCH_FADE_MS = 400
        private const val HOLD_BACK_TO_CANCEL_LAUNCH_MS = 600L
        private const val CANCEL_LAUNCH_HINT_DELAY_MS = 1_000L
        private const val BYTES_PER_MEGABYTE = 1024L * 1024L
        private const val SERVER_REACHABILITY_INTERVAL_MS = 15_000L
        private const val STATE_SCREEN = "navigation.screen"
        private const val STATE_GAME_DETAIL_PARENT = "navigation.gameDetailParent"
        private const val STATE_PLATFORM_ID = "navigation.platformId"
        private const val STATE_COLLECTION_ID = "navigation.collectionId"
        private const val STATE_ROM_ID = "navigation.romId"
        private const val STATE_GAME_DETAIL_ORIGIN_ROM_ID = "navigation.gameDetailOriginRomId"
        private const val STATE_GAME_DETAIL_HOME_SHELF = "navigation.gameDetailHomeShelf"
        private const val STATE_GAME_DETAIL_HOME_SHELF_FIRST_INDEX = "navigation.gameDetailHomeShelfFirstIndex"
        private const val STATE_GAME_DETAIL_HOME_SHELF_SCROLL_OFFSET = "navigation.gameDetailHomeShelfScrollOffset"
        private const val STATE_PENDING_GAME_CARD_FOCUS_ROM_ID = "navigation.pendingGameCardFocusRomId"
        private const val STATE_CONTROLLER_CORE_ID = "navigation.controllerCoreId"
        private const val STATE_BIOS_SYSTEM = "navigation.biosSystem"
        private const val STATE_SCREENSHOT_URLS = "navigation.screenshotUrls"
        private const val STATE_SCREENSHOT_INDEX = "navigation.screenshotIndex"
    }

    /** Maps a sidebar destination to the [Screen] it opens; SETTINGS has no native screen yet (out of scope, UI_REFACTOR.md). */
    private fun com.romm.androidtv.library.ui.NavDestination.toScreen(): Screen = when (this) {
        com.romm.androidtv.library.ui.NavDestination.HOME -> Screen.NATIVE_HOME
        com.romm.androidtv.library.ui.NavDestination.PLATFORMS -> Screen.NATIVE_PLATFORMS
        com.romm.androidtv.library.ui.NavDestination.COLLECTIONS -> Screen.NATIVE_COLLECTIONS
        com.romm.androidtv.library.ui.NavDestination.DOWNLOADED -> Screen.NATIVE_DOWNLOADED
        com.romm.androidtv.library.ui.NavDestination.SEARCH -> Screen.NATIVE_SEARCH
        com.romm.androidtv.library.ui.NavDestination.SETTINGS -> Screen.NATIVE_SETTINGS
    }

    private fun returnFromGameDetail() {
        pendingGameCardFocusId = gameDetailOriginRomId ?: selectedRomId
        currentScreen = gameDetailParent
    }

    override fun onSaveInstanceState(outState: Bundle) {
        super.onSaveInstanceState(outState)
        outState.putString(STATE_SCREEN, currentScreen.name)
        outState.putString(STATE_GAME_DETAIL_PARENT, gameDetailParent.name)
        selectedPlatformId?.let { outState.putLong(STATE_PLATFORM_ID, it) }
        selectedCollectionId?.let { outState.putLong(STATE_COLLECTION_ID, it) }
        selectedRomId?.let { outState.putLong(STATE_ROM_ID, it) }
        gameDetailOriginRomId?.let { outState.putLong(STATE_GAME_DETAIL_ORIGIN_ROM_ID, it) }
        gameDetailHomeShelf?.let { outState.putString(STATE_GAME_DETAIL_HOME_SHELF, it.name) }
        gameDetailHomeShelfViewport?.let { viewport ->
            outState.putInt(STATE_GAME_DETAIL_HOME_SHELF_FIRST_INDEX, viewport.firstVisibleItemIndex)
            outState.putInt(STATE_GAME_DETAIL_HOME_SHELF_SCROLL_OFFSET, viewport.firstVisibleItemScrollOffset)
        }
        pendingGameCardFocusId?.let { outState.putLong(STATE_PENDING_GAME_CARD_FOCUS_ROM_ID, it) }
        selectedControllerCoreId?.let { outState.putString(STATE_CONTROLLER_CORE_ID, it) }
        outState.putString(STATE_BIOS_SYSTEM, selectedBiosSystem.name)
        outState.putStringArrayList(STATE_SCREENSHOT_URLS, ArrayList(selectedScreenshotUrls))
        outState.putInt(STATE_SCREENSHOT_INDEX, selectedScreenshotIndex)
    }

    private fun restoreNavigationState(state: Bundle) {
        selectedPlatformId = state.takeIf { it.containsKey(STATE_PLATFORM_ID) }?.getLong(STATE_PLATFORM_ID)
        selectedCollectionId = state.takeIf { it.containsKey(STATE_COLLECTION_ID) }?.getLong(STATE_COLLECTION_ID)
        selectedRomId = state.takeIf { it.containsKey(STATE_ROM_ID) }?.getLong(STATE_ROM_ID)
        gameDetailOriginRomId = state.takeIf { it.containsKey(STATE_GAME_DETAIL_ORIGIN_ROM_ID) }
            ?.getLong(STATE_GAME_DETAIL_ORIGIN_ROM_ID)
            ?: selectedRomId
        gameDetailHomeShelf = state.getString(STATE_GAME_DETAIL_HOME_SHELF)
            ?.let { runCatching { com.romm.androidtv.library.ui.HomeShelf.valueOf(it) }.getOrNull() }
        gameDetailHomeShelfViewport = if (
            state.containsKey(STATE_GAME_DETAIL_HOME_SHELF_FIRST_INDEX) &&
            state.containsKey(STATE_GAME_DETAIL_HOME_SHELF_SCROLL_OFFSET)
        ) {
            com.romm.androidtv.library.ui.HomeShelfViewport(
                firstVisibleItemIndex = state.getInt(STATE_GAME_DETAIL_HOME_SHELF_FIRST_INDEX),
                firstVisibleItemScrollOffset = state.getInt(STATE_GAME_DETAIL_HOME_SHELF_SCROLL_OFFSET),
            )
        } else {
            null
        }
        pendingGameCardFocusId = state.takeIf { it.containsKey(STATE_PENDING_GAME_CARD_FOCUS_ROM_ID) }
            ?.getLong(STATE_PENDING_GAME_CARD_FOCUS_ROM_ID)
        selectedControllerCoreId = state.getString(STATE_CONTROLLER_CORE_ID)
        selectedScreenshotUrls = state.getStringArrayList(STATE_SCREENSHOT_URLS).orEmpty()
        selectedScreenshotIndex = state.getInt(STATE_SCREENSHOT_INDEX, 0)
        gameDetailParent = state.getString(STATE_GAME_DETAIL_PARENT)
            ?.let { runCatching { Screen.valueOf(it) }.getOrNull() }
            ?: Screen.NATIVE_HOME
        selectedBiosSystem = state.getString(STATE_BIOS_SYSTEM)
            ?.let { runCatching { BiosSystem.valueOf(it) }.getOrNull() }
            ?: BiosSystem.SEGA_CD

        val restoredScreen = state.getString(STATE_SCREEN)
            ?.let { runCatching { Screen.valueOf(it) }.getOrNull() }
            ?: Screen.NATIVE_HOME
        currentScreen = when (restoredScreen) {
            Screen.NATIVE_PLATFORM_DETAIL ->
                if (selectedPlatformId != null) restoredScreen else Screen.NATIVE_PLATFORMS
            Screen.NATIVE_COLLECTION_DETAIL ->
                if (selectedCollectionId != null) restoredScreen else Screen.NATIVE_COLLECTIONS
            Screen.NATIVE_GAME_DETAIL ->
                if (selectedRomId != null) restoredScreen else Screen.NATIVE_HOME
            Screen.NATIVE_SCREENSHOT_VIEWER ->
                if (selectedRomId != null && selectedScreenshotUrls.isNotEmpty()) {
                    restoredScreen
                } else if (selectedRomId != null) {
                    Screen.NATIVE_GAME_DETAIL
                } else {
                    Screen.NATIVE_HOME
                }
            Screen.NATIVE_CONTROLLER_CONFIG ->
                if (selectedControllerCoreId != null) restoredScreen else Screen.NATIVE_CONTROLLER_LIST
            Screen.NATIVE_TOUCH_CONTROLLER_EDITOR ->
                if (selectedControllerCoreId != null) restoredScreen else Screen.NATIVE_TOUCH_CONTROLLER_LIST
            Screen.NATIVE_CONFLICT, Screen.NATIVE_QUARANTINE,
            Screen.NATIVE_SAVE_PICKER, Screen.NATIVE_VERSION_PICKER ->
                if (selectedRomId != null) Screen.NATIVE_GAME_DETAIL else Screen.NATIVE_HOME
            else -> restoredScreen
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        if (shouldFinishDuplicateLauncherActivity(
                isTaskRoot = isTaskRoot,
                action = intent.action,
                categories = intent.categories,
            )
        ) {
            Log.i(TAG, "onCreate: discarding duplicate launcher activity above retained task")
            finish()
            return
        }
        lifecycleScope.launch {
            while (true) {
                val session = sessionStore.current()
                if (session != null) {
                    serverReachable.value =
                        authRepository.checkHeartbeat(session.origin) is
                            com.romm.androidtv.network.HeartbeatCallResult.Success
                } else {
                    serverReachable.value = true
                }
                kotlinx.coroutines.delay(SERVER_REACHABILITY_INTERVAL_MS)
            }
        }

        enableEdgeToEdge()

        // Initialize controller router and register device listener
        val inputManager = getSystemService(INPUT_SERVICE) as InputManager
        inputManager.registerInputDeviceListener(controllerRouter, null)
        // Phase 4: also listen for disconnects so an in-progress capture cancels
        // when the assigned controller is physically removed.
        inputManager.registerInputDeviceListener(captureCoordinator, null)
        controllerRouter.attachLifecycle(this)
        controllerRouter.restorePreferredSlotAssignments(
            controllerAssignmentStore.loadPreferredReconnectKeys(),
        )
        // Enumerate controllers already connected before listener registration.
        // Without this, controllers plugged in before app launch are never assigned.
        controllerRouter.enumerateExistingDevices(inputManager)
        // On lifecycle START, re-enumerate controllers. deactivate() on STOP clears
        // all device-to-slot mappings; this restores them when the Activity resumes.
        lifecycle.addObserver(LifecycleEventObserver { _, event ->
            if (event == Lifecycle.Event.ON_START) {
                controllerRouter.enumerateExistingDevices(inputManager)
            }
        })

        // Phase B: register ActivityResultLauncher for EmulationActivity result.
        emulationLauncher = registerForActivityResult(ActivityResultContracts.StartActivityForResult()) { result ->
            handleEmulationActivityResult(result)
        }

        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)

        if (BuildConfig.DEBUG) {
            WebView.setWebContentsDebuggingEnabled(true)
        }

        Log.d(TAG, "onCreate: savedInstanceState=$savedInstanceState intent=$intent")

        // Back navigation: NATIVE_HOME exits the app; every other screen returns to
        // NATIVE_HOME (or its immediate parent) — Native Library is the app's single
        // root screen (UI_REFACTOR.md section 5). Android Back is always reserved —
        // never delegated to WebView.
        onBackPressedDispatcher.addCallback(this, object : OnBackPressedCallback(true) {
            override fun handleOnBackPressed() {
                // Phase 5a (spec section 5.4): during onboarding, Back drives the step machine
                // (Welcome → finish, Server → Welcome, Credentials → Server). The editing
                // text-field wrapper consumes Back while a field is focused, so this
                // Activity-level handler only fires once the keyboard is dismissed.
                if (appMode == OnboardingRoutingPolicy.AppMode.ONBOARDING) {
                    handleOnboardingBack()
                    return
                }
                // The Back gesture of a phone arrives here instead of as a key, so it can't be
                // held as LaunchTransitionOverlay asks of a Back key.
                if (preLaunchState?.isStaging == true) {
                    cancelStaging()
                    return
                }
                when (currentScreen) {
                    // finish() exits the activity directly. Calling
                    // onBackPressedDispatcher.onBackPressed() here would re-invoke this
                    // very callback (it's still enabled), causing infinite recursion and
                    // a StackOverflowError crash.
                    Screen.NATIVE_HOME -> finish()
                    Screen.NATIVE_PLATFORMS, Screen.NATIVE_COLLECTIONS, Screen.NATIVE_SEARCH, Screen.NATIVE_SETTINGS ->
                        currentScreen = Screen.NATIVE_HOME
                    Screen.NATIVE_BIOS_CONFIGURATION -> currentScreen = Screen.NATIVE_SETTINGS
                    Screen.NATIVE_CONTROLLER_LIST -> currentScreen = Screen.NATIVE_SETTINGS
                    Screen.NATIVE_CONTROLLER_CONFIG, Screen.NATIVE_STREAM_PAUSE_SHORTCUT ->
                        currentScreen = Screen.NATIVE_CONTROLLER_LIST
                    Screen.NATIVE_TOUCH_CONTROLLER_LIST -> currentScreen = Screen.NATIVE_SETTINGS
                    Screen.NATIVE_TOUCH_CONTROLLER_EDITOR ->
                        currentScreen = Screen.NATIVE_TOUCH_CONTROLLER_LIST
                    Screen.NATIVE_PLATFORM_DETAIL -> currentScreen = Screen.NATIVE_PLATFORMS
                    Screen.NATIVE_COLLECTION_DETAIL -> currentScreen = Screen.NATIVE_COLLECTIONS
                    Screen.NATIVE_GAME_DETAIL -> returnFromGameDetail()
                    Screen.NATIVE_SCREENSHOT_VIEWER -> currentScreen = Screen.NATIVE_GAME_DETAIL
                    Screen.NATIVE_SAVE_PICKER -> {
                        // Dismiss picker; no filesystem/Room/network mutation occurred yet.
                        savePickerState = null
                        savePickerStagedOutcome = null
                        currentScreen = Screen.NATIVE_GAME_DETAIL
                    }
                    Screen.NATIVE_VERSION_PICKER -> {
                        // Dismiss picker; no filesystem/Room/network mutation occurred yet.
                        versionPickerState = null
                        currentScreen = Screen.NATIVE_GAME_DETAIL
                    }
                    Screen.NATIVE_CONFLICT, Screen.NATIVE_QUARANTINE -> {
                        // Dismiss overlay; return to the game detail screen for this ROM.
                        preLaunchState?.clear()
                        preLaunchState = null
                        currentScreen = Screen.NATIVE_GAME_DETAIL
                    }
                    else -> currentScreen = Screen.NATIVE_HOME
                }
            }
        })

        // Phase 5a: select the root AppMode SYNCHRONOUSLY, before setContent renders its
        // first branch. This prevents a Home flash and prevents unauthorized library calls
        // during onboarding (spec sections 2.2, 5.1). MAIN requires a coherent session record
        // AND a matching durable client token AND canonical origin agreement.
        val startupProfile = settingsRepository.currentProfile()
        val startupSession = sessionStore.current()
        val startupToken = startupSession?.let { s ->
            clientTokenStore.getToken(s.origin, s.username.orEmpty())
        }
        appMode = OnboardingRoutingPolicy.decide(startupSession, startupProfile.origin, startupToken != null)
        if (appMode == OnboardingRoutingPolicy.AppMode.MAIN && savedInstanceState != null) {
            restoreNavigationState(savedInstanceState)
        }
        Log.d(DIAG_TAG, "MainActivity.onCreate: appMode=${appMode.name}")

        // Startup: verify existing session via lifecycle-aware coroutine. Runs ONLY in
        // AppMode.MAIN — during onboarding we must not import cookies or verify a session
        // (no unauthorized native calls). It refreshes cookies/session state in the background.
        lifecycleScope.launch {
            if (appMode != OnboardingRoutingPolicy.AppMode.MAIN) {
                Log.d(TAG, "Startup: skipping session verification (appMode=$appMode)")
                return@launch
            }
            val origin = currentOrigin
            Log.d(TAG, "Startup: origin configured=${origin.isNotBlank()}")
            val sessionBefore = sessionStore.current()
            val sessionPresent = sessionBefore != null
            Log.d(DIAG_TAG, "MainActivity.startup: sessionPresent=$sessionPresent")
            if (origin.isNotBlank()) {
                // Native startup is authenticated by the durable client token. Browser
                // cookies are optional and remain scoped to the settings WebView.
                Log.d(TAG, "Startup: verifying durable session")
                val result = authRepository.verifyDurableSession(origin)
                Log.d(TAG, "Startup: verify success=${result is AuthFlowResult.Success}")

                when (result) {
                    is AuthFlowResult.Success -> {
                        verifiedUser = result.verifiedUser
                        authResult = result
                        // Keep WebView cookies fresh (it remains available as a settings-only
                        // fallback), but boot straight into Native Library — it no longer requires
                        // a manual Back-out-of-WebView step to reach.
                        Log.d(TAG, "Startup: session valid, syncing cookies")
                        authRepository.syncCookiesToWebView(origin)
                        refreshStreamingConfigIfNeeded()
                        if (savedInstanceState == null) {
                            currentScreen = Screen.NATIVE_HOME
                        }
                        Log.d(DIAG_TAG, "MainActivity.startup: nav NATIVE_HOME verify=success")
                    }
                    is AuthFlowResult.Failure -> {
                        authResult = result
                        Log.d(TAG, "Startup: verify failed error=${result.error} httpCode=${result.httpCode}")
                        Log.d(DIAG_TAG, "MainActivity.startup: verify failure error=${result.error.name} httpCode=${result.httpCode}")
                        // Only clear stale session when authentication is definitively expired/invalid.
                        // Transient network/TLS errors must NOT clear the SessionStore — the cookies
                        // may still be valid and a retry on next launch could succeed.
                        if (result.error == com.romm.androidtv.network.AuthError.VERIFICATION_FAILED) {
                            val stale = sessionStore.current()
                            if (stale != null) {
                                Log.d(TAG, "Startup: clearing expired session usernamePresent=${stale.username != null}")
                                authRepository.clearExpiredSession(stale.origin, stale.username ?: "")
                                routeToCredentials(stale.username)
                            }
                        }
                    }
                }
            }
        }

        setContent {
            com.romm.androidtv.platform.ProvideDeviceProfile {
            // Phase 4 PLACEHOLDER: cancel any in-progress capture whenever the
            // active screen changes. The actual capture-triggering UI (pause /
            // controller-config screens) does not exist yet — it arrives in
            // Phase 5/7 — so this generic hook guarantees a capture can never
            // survive a screen transition. Revisit when that UI is wired.
            LaunchedEffect(Unit) {
                snapshotFlow { currentScreen }.collect { captureCoordinator.cancel() }
            }
            // Keep the active theme in sync with the persisted preference so a
            // saved selection survives process restarts (it also live-updates
            // when changed from the Settings screen).
            LaunchedEffect(Unit) {
                settingsRepository.themeFlow.collect {
                    applyTheme(com.romm.androidtv.library.RommTheme.fromStorage(it))
                }
            }
            com.romm.androidtv.library.ui.RommTvTheme {
                Surface(
                    modifier = Modifier.fillMaxSize(),
                    color = Color.Black
        ) {
            if (appMode == OnboardingRoutingPolicy.AppMode.ONBOARDING) {
                OnboardingHost()
            } else {
                when (currentScreen) {
                Screen.NATIVE_HOME, Screen.NATIVE_PLATFORMS, Screen.NATIVE_COLLECTIONS,
                        Screen.NATIVE_DOWNLOADED, Screen.NATIVE_SEARCH,
                        Screen.NATIVE_SETTINGS, Screen.NATIVE_PLATFORM_DETAIL, Screen.NATIVE_COLLECTION_DETAIL,
                        Screen.NATIVE_GAME_DETAIL, Screen.NATIVE_CONFLICT, Screen.NATIVE_QUARANTINE,
                        Screen.NATIVE_SAVE_PICKER, Screen.NATIVE_VERSION_PICKER, Screen.NATIVE_BIOS_CONFIGURATION,
                        Screen.NATIVE_CONTROLLER_LIST, Screen.NATIVE_CONTROLLER_CONFIG, Screen.NATIVE_STREAM_PAUSE_SHORTCUT,
                        Screen.NATIVE_TOUCH_CONTROLLER_LIST, Screen.NATIVE_TOUCH_CONTROLLER_EDITOR,
                        Screen.NATIVE_SCREENSHOT_VIEWER -> {
                            val homeViewModel: com.romm.androidtv.library.HomeViewModel = androidx.lifecycle.viewmodel.compose.viewModel(
                                factory = com.romm.androidtv.library.HomeViewModel.Factory(
                                    libraryRepository,
                                    hideUnsupportedSystems = { settingsRepository.hideUnsupportedSystems() },
                                    hideUnsupportedSystemsFlow = settingsRepository.hideUnsupportedSystemsFlow,
                                    refreshEvents = libraryRefreshEvents,
                                    onRetrySucceeded = { libraryRefreshEvents.tryEmit(Unit) },
                                    extraSupportedSlugs = ::currentStreamablePlatformSlugs,
                                    extraSupportedSlugsFlow = streamablePlatformSlugsFlow,
                                )
                            )
                            // Re-fetch Continue Playing right after exiting a game (continuePlayingRefreshTick's
                            // doc comment) instead of waiting for the next cold app start. Skips the initial
                            // tick==0 composition since HomeViewModel.init already loads it once.
                            androidx.compose.runtime.LaunchedEffect(continuePlayingRefreshTick) {
                                if (continuePlayingRefreshTick > 0) {
                                    homeViewModel.retryContinuePlaying()
                                }
                            }
                            com.romm.androidtv.library.ui.RommTvTheme {
                                val downloadQueueState by downloadQueue.state.collectAsState()
                                val serverOnlineGlobal by serverReachable.collectAsState()
                                val downloadedRomIds = remember(cacheRefreshTick, downloadQueueState.completedVersion) {
                                    contentCache.downloadedRomIds()
                                }
                                val enqueueLibraryRoms: (List<com.romm.androidtv.library.LibraryRom>) -> Unit = { romsToQueue ->
                                    downloadQueue.enqueueAll(
                                        romsToQueue.map { rom ->
                                            com.romm.androidtv.library.RomDownloadRequest(
                                                romId = rom.id,
                                                title = rom.title,
                                                platformDisplayName = rom.platformDisplayName,
                                                platformSlug = rom.platformSlug,
                                                coverUrl = rom.coverUrl,
                                            )
                                        },
                                    )
                                }
                                when (currentScreen) {
                                    Screen.NATIVE_PLATFORM_DETAIL -> {
                                        val platformId = selectedPlatformId
                                        if (platformId != null) {
                                            val homeState by homeViewModel.uiState.collectAsState()
                                            val platformTitle = (homeState.platforms as? com.romm.androidtv.library.SectionState.Loaded)
                                                ?.data
                                                ?.firstOrNull { it.id == platformId }
                                                ?.displayName
                                                ?: "Platform"
                                            val gridViewModel: com.romm.androidtv.library.RomGridViewModel = androidx.lifecycle.viewmodel.compose.viewModel(
                                                key = "platform-detail-$platformId",
                                                factory = com.romm.androidtv.library.RomGridViewModel.Factory(
                                                    libraryRepository,
                                                    com.romm.androidtv.library.RomQuery.ByPlatform(platformId),
                                                    hideUnsupportedSystems = { settingsRepository.hideUnsupportedSystems() },
                                                    hideUnsupportedSystemsFlow = settingsRepository.hideUnsupportedSystemsFlow,
                                                    refreshEvents = libraryRefreshEvents,
                                                    extraSupportedSlugs = ::currentStreamablePlatformSlugs,
                                                    extraSupportedSlugsFlow = streamablePlatformSlugsFlow,
                                                ),
                                            )
                                            com.romm.androidtv.library.ui.RomGridScreen(
                                                title = platformTitle,
                                                viewModel = gridViewModel,
                                                onOpenGameDetail = { romId ->
                                                    pendingGameCardFocusId = null
                                                    selectedRomId = romId
                                                    gameDetailOriginRomId = romId
                                                    gameDetailHomeShelf = null
                                                    gameDetailParent = Screen.NATIVE_PLATFORM_DETAIL
                                                    currentScreen = Screen.NATIVE_GAME_DETAIL
                                                },
                                                onBack = { currentScreen = Screen.NATIVE_PLATFORMS },
                                                restoreFocusRomId = pendingGameCardFocusId,
                                                onFocusRestored = { pendingGameCardFocusId = null },
                                                downloadedRomIds = downloadedRomIds,
                                                downloadQueue = downloadQueueState,
                                                isOnline = serverOnlineGlobal,
                                                onDownloadRoms = enqueueLibraryRoms,
                                            )
                                        }
                                    }
                                    Screen.NATIVE_COLLECTION_DETAIL -> {
                                        val collectionId = selectedCollectionId
                                        if (collectionId != null) {
                                            val homeState by homeViewModel.uiState.collectAsState()
                                            val collectionTitle = (homeState.collections as? com.romm.androidtv.library.SectionState.Loaded)
                                                ?.data
                                                ?.firstOrNull { it.id == collectionId }
                                                ?.name
                                                ?: "Collection"
                                            val gridViewModel: com.romm.androidtv.library.RomGridViewModel = androidx.lifecycle.viewmodel.compose.viewModel(
                                                key = "collection-detail-$collectionId",
                                                factory = com.romm.androidtv.library.RomGridViewModel.Factory(
                                                    libraryRepository,
                                                    com.romm.androidtv.library.RomQuery.ByCollection(collectionId),
                                                    hideUnsupportedSystems = { settingsRepository.hideUnsupportedSystems() },
                                                    hideUnsupportedSystemsFlow = settingsRepository.hideUnsupportedSystemsFlow,
                                                    refreshEvents = libraryRefreshEvents,
                                                    extraSupportedSlugs = ::currentStreamablePlatformSlugs,
                                                    extraSupportedSlugsFlow = streamablePlatformSlugsFlow,
                                                ),
                                            )
                                            com.romm.androidtv.library.ui.RomGridScreen(
                                                title = collectionTitle,
                                                viewModel = gridViewModel,
                                                onOpenGameDetail = { romId ->
                                                    pendingGameCardFocusId = null
                                                    selectedRomId = romId
                                                    gameDetailOriginRomId = romId
                                                    gameDetailHomeShelf = null
                                                    gameDetailParent = Screen.NATIVE_COLLECTION_DETAIL
                                                    currentScreen = Screen.NATIVE_GAME_DETAIL
                                                },
                                                onBack = { currentScreen = Screen.NATIVE_COLLECTIONS },
                                                restoreFocusRomId = pendingGameCardFocusId,
                                                onFocusRestored = { pendingGameCardFocusId = null },
                                                downloadedRomIds = downloadedRomIds,
                                                downloadQueue = downloadQueueState,
                                                isOnline = serverOnlineGlobal,
                                                onDownloadRoms = enqueueLibraryRoms,
                                            )
                                        }
                                    }
                                    Screen.NATIVE_GAME_DETAIL -> {
                                        val romId = selectedRomId
                                        if (romId != null) {
                                            val detailViewModel: com.romm.androidtv.library.RomDetailViewModel = androidx.lifecycle.viewmodel.compose.viewModel(
                                                key = "game-detail-$romId",
                                                    factory = com.romm.androidtv.library.RomDetailViewModel.Factory(
                                                        libraryRepository,
                                                        romId,
                                                        refreshEvents = libraryRefreshEvents,
                                                        offlineDetail = { cachedRomDetail(romId) },
                                                        onLibraryMutated = { libraryRefreshEvents.tryEmit(Unit) },
                                                    ),
                                            )
                                            // Production overlay: only conflict/quarantine (blocking) overlays replace the game detail screen.
                                            // Error-only states render inline within GameDetailScreen.
                                            val state = preLaunchState
                                            if (state != null && state.matchesScope(romId, state.sessionId) && state.hasBlockingOverlay) {
                                                renderPreLaunchOverlay(state)
                                            } else {
                                                    val serverOnline by serverReachable.collectAsState()
                                                    com.romm.androidtv.library.ui.GameDetailScreen(
                                                            viewModel = detailViewModel,
                                                            onBack = ::returnFromGameDetail,
                                                            onPlay = { playRomId ->
                                                            nativeLibraryOnPlay(playRomId)
                                                        },
                                                        onChooseSave = { chooseRomId ->
                                                            nativeLibraryOnChooseSave(chooseRomId)
                                                        },
                                                        onChooseVersion = { chooseRomId ->
                                                            nativeLibraryOnChooseVersion(chooseRomId)
                                                        },
                                                        isOffline = !serverOnline,
                                                        isAvailableOffline = remember(romId, cacheRefreshTick, downloadQueueState.completedVersion) {
                                                            contentCache.isRomPlayableOffline(romId)
                                                        },
                                                        downloadStatus = state?.takeIf { it.matchesScope(romId, it.sessionId) }?.download
                                                            ?: downloadQueueState.statusFor(romId),
                                                        onDownload = { detail ->
                                                            downloadQueue.enqueue(
                                                                com.romm.androidtv.library.RomDownloadRequest(
                                                                    romId = detail.id,
                                                                    title = detail.title,
                                                                    platformDisplayName = detail.platformDisplayName,
                                                                    platformSlug = detail.platformSlug,
                                                                    coverUrl = detail.coverUrl,
                                                                ),
                                                            )
                                                        },
                                                        onCancelDownload = { cancelId ->
                                                            downloadQueue.cancel(cancelId)
                                                        },
                                                        onRemoveDownload = { removeId ->
                                                            lifecycleScope.launch {
                                                                withContext(Dispatchers.IO) {
                                                                    contentCache.removeDownloadedRom(removeId)
                                                                }
                                                                cacheRefreshTick++
                                                            }
                                                        },
                                                        isStaging = state?.let { s ->
                                                            s.matchesScope(romId, s.sessionId) && s.isStaging
                                                        } ?: false,
                                                        errorMessage = state?.let { s ->
                                                            if (s.matchesScope(romId, s.sessionId)) s.errorMessage else null
                                                        },
                                                        onDismissError = {
                                                            // Clear error-only overlay; Play re-enabled.
                                                            preLaunchState = null
                                                        },
                                                        isAuthExpired = state?.let { s ->
                                                            s.matchesScope(romId, s.sessionId) && s.isAuthExpired
                                                        } ?: false,
                                                         onLogin = {
                                                             // Navigate to Native Settings, where login now lives; do NOT auto-submit credentials.
                                                             Log.d(DIAG_TAG, "MainActivity.nav: NATIVE_GAME_DETAIL->NATIVE_SETTINGS authExpiredPrompt")
                                                             preLaunchState = null
                                                             currentScreen = Screen.NATIVE_SETTINGS
                                                         },
                                                         biosState = requiredBiosState,
                                                         onCheckBios = ::checkRequiredBiosAvailability,
                                                         streamingConfig = if (settingsRepository.showStreamableGamesFlow.collectAsState().value) streamingConfig else null,
                                                         streamResumeChoice = chosenStreamChoices[romId] ?: com.romm.androidtv.romm.StreamResumeChoice.Latest,
                                                         onStream = { streamRomId, streamRomTitle, container, multiplayer ->
                                                             launchStreamingActivity(streamRomId, streamRomTitle, container, multiplayer)
                                                         },
                                                         bearerTokenForVideo = sessionStore.current()?.let { sess ->
                                                             clientTokenStore.getToken(sess.origin, sess.username.orEmpty())?.raw
                                                         },
                                                         serverOriginForVideo = sessionStore.current()?.origin,
                                                         onOpenScreenshot = { urls, index ->
                                                             selectedScreenshotUrls = urls
                                                             selectedScreenshotIndex = index
                                                             currentScreen = Screen.NATIVE_SCREENSHOT_VIEWER
                                                         },
                                                    )
                                                    LaunchedEffect(romId, serverOnline) {
                                                        if (serverOnline) refreshStreamingConfigIfNeeded()
                                                    }
                                            }
                                        }
                                    }
                                    Screen.NATIVE_SCREENSHOT_VIEWER -> {
                                        com.romm.androidtv.library.ui.ScreenshotViewerScreen(
                                            screenshotUrls = selectedScreenshotUrls,
                                            initialIndex = selectedScreenshotIndex,
                                        )
                                    }
                                    Screen.NATIVE_CONFLICT -> {
                                        val state = preLaunchState
                                        if (state != null && state.conflictModel != null) {
                                            renderPreLaunchOverlay(state)
                                        } else {
                                            // Safety fallback: return to game detail.
                                            preLaunchState = null
                                            currentScreen = Screen.NATIVE_GAME_DETAIL
                                        }
                                    }
                                    Screen.NATIVE_QUARANTINE -> {
                                        val state = preLaunchState
                                        if (state != null && state.quarantineModel != null) {
                                            renderPreLaunchOverlay(state)
                                        } else {
                                            // Safety fallback: return to game detail.
                                            preLaunchState = null
                                            currentScreen = Screen.NATIVE_GAME_DETAIL
                                        }
                                    }
                                    Screen.NATIVE_SAVE_PICKER -> {
                                        val pickerState = savePickerState
                                        if (pickerState != null) {
                                            com.romm.androidtv.library.ui.SavePickerScreen(
                                                state = pickerState,
                                                onSelect = { entry -> nativeLibraryOnChooseSaveSelected(entry) },
                                                onPlayInSlot = { slot -> nativeLibraryOnPlayInSlot(slot) },
                                                onSelectStreamChoice = { choice ->
                                                    selectedRomId?.let { id ->
                                                        chosenStreamChoices = if (choice is com.romm.androidtv.romm.StreamResumeChoice.Latest) {
                                                            chosenStreamChoices - id
                                                        } else {
                                                            chosenStreamChoices + (id to choice)
                                                        }
                                                    }
                                                    savePickerState = null
                                                    savePickerStagedOutcome = null
                                                    currentScreen = Screen.NATIVE_GAME_DETAIL
                                                },
                                                onBack = {
                                                    savePickerState = null
                                                    savePickerStagedOutcome = null
                                                    currentScreen = Screen.NATIVE_GAME_DETAIL
                                                },
                                                onRetry = {
                                                    selectedRomId?.let { nativeLibraryOnChooseSave(it) }
                                                },
                                            )
                                        } else {
                                            // Safety fallback: return to game detail.
                                            currentScreen = Screen.NATIVE_GAME_DETAIL
                                        }
                                    }
                                    Screen.NATIVE_VERSION_PICKER -> {
                                        val pickerState = versionPickerState
                                        if (pickerState != null) {
                                            com.romm.androidtv.library.ui.VersionPickerScreen(
                                                state = pickerState,
                                                onSelect = { entry -> nativeLibraryOnVersionSelected(entry) },
                                                onBack = {
                                                    versionPickerState = null
                                                    currentScreen = Screen.NATIVE_GAME_DETAIL
                                                },
                                                onRetry = {
                                                    selectedRomId?.let { nativeLibraryOnChooseVersion(it) }
                                                },
                                            )
                                        } else {
                                            // Safety fallback: return to game detail.
                                            currentScreen = Screen.NATIVE_GAME_DETAIL
                                        }
                                    }
                                    Screen.NATIVE_PLATFORMS -> {
                                        val state by homeViewModel.uiState.collectAsState()
                                        com.romm.androidtv.library.ui.LibraryScaffold(
                                            current = com.romm.androidtv.library.ui.NavDestination.PLATFORMS,
                                            onNavigate = { destination -> currentScreen = destination.toScreen() },
                                            activeDownloadCount = downloadQueueState.activeCount,
                                        ) {
                                            com.romm.androidtv.library.ui.PlatformsScreen(
                                                state = state.platforms,
                                                onRetry = homeViewModel::retryPlatforms,
                                                onOpenPlatform = { platformId ->
                                                    selectedPlatformId = platformId
                                                    currentScreen = Screen.NATIVE_PLATFORM_DETAIL
                                                },
                                            )
                                        }
                                    }
                                    Screen.NATIVE_COLLECTIONS -> {
                                        val state by homeViewModel.uiState.collectAsState()
                                        com.romm.androidtv.library.ui.LibraryScaffold(
                                            current = com.romm.androidtv.library.ui.NavDestination.COLLECTIONS,
                                            onNavigate = { destination -> currentScreen = destination.toScreen() },
                                            activeDownloadCount = downloadQueueState.activeCount,
                                        ) {
                                            com.romm.androidtv.library.ui.CollectionsScreen(
                                                state = state.collections,
                                                onRetry = homeViewModel::retryCollections,
                                                onOpenCollection = { collectionId ->
                                                    selectedCollectionId = collectionId
                                                    currentScreen = Screen.NATIVE_COLLECTION_DETAIL
                                                },
                                            )
                                        }
                                    }
                                    Screen.NATIVE_DOWNLOADED -> {
                                        var clearingCache by remember { mutableStateOf(false) }
                                        val downloadedRoms = remember(cacheRefreshTick, downloadQueueState.completedVersion) {
                                            contentCache.downloadedRoms().map { cached ->
                                                com.romm.androidtv.library.LibraryRom(
                                                    id = cached.remoteId,
                                                    title = cached.title.ifBlank {
                                                        cached.fileName.substringBeforeLast('.')
                                                    },
                                                    platformDisplayName =
                                                        cached.platformDisplayName.ifBlank {
                                                            cached.platformSlug
                                                        },
                                                    platformSlug = cached.platformSlug,
                                                    coverUrl = cached.coverUrl,
                                                    lastPlayedIso = null,
                                                    nowPlaying = false,
                                                )
                                            }
                                        }
                                        val cacheSizeBytes = remember(cacheRefreshTick, downloadQueueState.completedVersion) {
                                            contentCache.downloadedRomsTotalSizeBytes()
                                        }
                                        com.romm.androidtv.library.ui.LibraryScaffold(
                                            current = com.romm.androidtv.library.ui.NavDestination.DOWNLOADED,
                                            onNavigate = { destination -> currentScreen = destination.toScreen() },
                                            activeDownloadCount = downloadQueueState.activeCount,
                                        ) {
                                            com.romm.androidtv.library.ui.DownloadedGamesScreen(
                                                roms = downloadedRoms,
                                                cacheSizeBytes = cacheSizeBytes,
                                                clearingCache = clearingCache,
                                                downloadQueue = downloadQueueState,
                                                onCancelDownload = { cancelId -> downloadQueue.cancel(cancelId) },
                                                onCancelAllDownloads = { downloadQueue.cancelAll() },
                                                onRetryDownload = { req -> downloadQueue.enqueue(req) },
                                                onClearCache = {
                                                    if (clearingCache) return@DownloadedGamesScreen
                                                    clearingCache = true
                                                    lifecycleScope.launch {
                                                        withContext(Dispatchers.IO) {
                                                            contentCache.clearDownloadedRoms()
                                                        }
                                                        clearingCache = false
                                                        cacheRefreshTick++
                                                    }
                                                },
                                                onOpenGame = { romId ->
                                                        selectedRomId = romId
                                                        gameDetailOriginRomId = romId
                                                        gameDetailParent = Screen.NATIVE_DOWNLOADED
                                                        currentScreen = Screen.NATIVE_GAME_DETAIL
                                                    },
                                                )
                                            }
                                        }
                                        Screen.NATIVE_SEARCH -> com.romm.androidtv.library.ui.LibraryScaffold(
                                        current = com.romm.androidtv.library.ui.NavDestination.SEARCH,
                                        onNavigate = { destination -> currentScreen = destination.toScreen() },
                                        activeDownloadCount = downloadQueueState.activeCount,
                                    ) {
                                        com.romm.androidtv.library.ui.SearchScreen(
                                            repository = libraryRepository,
                                            onGameSelected = { romId ->
                                                pendingGameCardFocusId = null
                                                selectedRomId = romId
                                                gameDetailOriginRomId = romId
                                                gameDetailHomeShelf = null
                                                gameDetailParent = Screen.NATIVE_SEARCH
                                                currentScreen = Screen.NATIVE_GAME_DETAIL
                                            },
                                            restoreFocusRomId = pendingGameCardFocusId,
                                            onFocusRestored = { pendingGameCardFocusId = null },
                                            hideUnsupportedSystems = { settingsRepository.hideUnsupportedSystems() },
                                            hideUnsupportedSystemsFlow = settingsRepository.hideUnsupportedSystemsFlow,
                                            refreshEvents = libraryRefreshEvents,
                                            extraSupportedSlugs = ::currentStreamablePlatformSlugs,
                                            extraSupportedSlugsFlow = streamablePlatformSlugsFlow,
                                            downloadedRomIds = downloadedRomIds,
                                            downloadQueue = downloadQueueState,
                                            isOnline = serverOnlineGlobal,
                                            onDownloadRoms = enqueueLibraryRoms,
                                        )
                                    }
                                    Screen.NATIVE_SETTINGS -> {
                                        com.romm.androidtv.library.ui.LibraryScaffold(
                                            current = com.romm.androidtv.library.ui.NavDestination.SETTINGS,
                                            onNavigate = { destination -> currentScreen = destination.toScreen() },
                                            activeDownloadCount = downloadQueueState.activeCount,
                                        ) {
                                            com.romm.androidtv.library.ui.SettingsScreen(
                                                viewModelFactory = com.romm.androidtv.library.SettingsViewModel.Factory(
                                                    settingsRepository,
                                                    sessionStore,
                                                    authRepository,
                                                    BuildConfig.ROMM_ORIGIN,
                                                    onSessionInvalidated = {
                                                        // Phase 5a (spec section 5.3): explicit logout or a server-origin
                                                        // change invalidated the session. Clear residual cookies and
                                                        // account-scoped UI state, then route to onboarding (Server step)
                                                        // with the current origin prefilled; do NOT show Home.
                                                        verifiedUser = null
                                                        authResult = null
                                                        onboardingReturnToSettings = false
                                                        streamingConfig = null
                                                        joinableSessions = emptyList()
                                                        chosenStreamChoices = emptyMap()
                                                        lifecycleScope.launch {
                                                            runCatching { RommOkHttpClient.cookieSyncJar.clearAllSuspend() }
                                                        }
                                                        enterOnboarding(startStep = OnboardingStep.SERVER)
                                                    },
                                                    onLoginSuccess = {
                                                        // Existing view models may still contain responses fetched
                                                        // before credentials were available.
                                                        libraryRefreshEvents.tryEmit(Unit)
                                                        currentScreen = Screen.NATIVE_HOME
                                                    },
                                                ),
                                                onOpenSegaCdBios = {
                                                    selectedBiosSystem = BiosSystem.SEGA_CD
                                                    currentScreen = Screen.NATIVE_BIOS_CONFIGURATION
                                                },
                                                onOpenPlayStationBios = {
                                                    selectedBiosSystem = BiosSystem.PLAYSTATION
                                                    currentScreen = Screen.NATIVE_BIOS_CONFIGURATION
                                                },
                                                onOpenControllerSettings = {
                                                    currentScreen = Screen.NATIVE_CONTROLLER_LIST
                                                },
                                                onOpenOnScreenControllerSettings = {
                                                    currentScreen = Screen.NATIVE_TOUCH_CONTROLLER_LIST
                                                },
                                                onSignInWithQrOrOidc = {
                                                    onboardingReturnToSettings = true
                                                    lifecycleScope.launch {
                                                        routeToCredentials(sessionStore.current()?.username)
                                                    }
                                                },
                                            )
                                        }
                                    }
                                    Screen.NATIVE_CONTROLLER_LIST -> {
                                        val streamingConfigState by controllerConfigRepository
                                            .observeCore(com.romm.androidtv.controller.config.CoreControllerProfiles.STREAMING_CORE_ID)
                                            .collectAsState(
                                                initial = com.romm.androidtv.controller.config.CoreControllerConfig(
                                                    com.romm.androidtv.controller.config.CoreControllerProfiles.STREAMING_CORE_ID,
                                                    com.romm.androidtv.controller.config.CoreControllerProfiles.streamingProfile.defaults,
                                                ),
                                            )
                                        val streamingShortcutLabel = remember(streamingConfigState) {
                                            com.romm.androidtv.controller.config.StreamPauseShortcut
                                                .fromConfig(streamingConfigState)
                                                .summaryLabel(com.romm.androidtv.controller.config.BindingLabelFormatter::label)
                                        }
                                        com.romm.androidtv.controller.ui.ControllerConsoleListScreen(
                                            profiles = com.romm.androidtv.controller.config.CoreControllerProfiles.forApprovedCores(),
                                            streamingShortcutLabel = streamingShortcutLabel,
                                            onSelectStreaming = {
                                                currentScreen = Screen.NATIVE_STREAM_PAUSE_SHORTCUT
                                            },
                                            onSelectCore = { coreId ->
                                                selectedControllerCoreId = coreId
                                                currentScreen = Screen.NATIVE_CONTROLLER_CONFIG
                                            },
                                            onBack = { currentScreen = Screen.NATIVE_SETTINGS },
                                        )
                                    }
                                    Screen.NATIVE_STREAM_PAUSE_SHORTCUT -> {
                                        com.romm.androidtv.controller.ui.StreamPauseShortcutScreen(
                                            repository = controllerConfigRepository,
                                            captureCoordinator = captureCoordinator,
                                            connectedDevicesProvider = {
                                                controllerRouter.connectedPhysicalDeviceAssignments().map { (deviceId, slotIndex) ->
                                                    val device = InputDevice.getDevice(deviceId)
                                                    com.romm.androidtv.controller.ui.ConnectedControllerInfo(
                                                        deviceId = deviceId,
                                                        name = device?.name,
                                                        slotIndex = slotIndex,
                                                    )
                                                }
                                            },
                                            onBack = { currentScreen = Screen.NATIVE_CONTROLLER_LIST },
                                        )
                                    }
                                    Screen.NATIVE_CONTROLLER_CONFIG -> {
                                        val profile = selectedControllerCoreId?.let {
                                            com.romm.androidtv.controller.config.CoreControllerProfiles.byCoreId(it)
                                        }
                                        if (profile == null) {
                                            Log.w(
                                                "MainActivity",
                                                "Controller config opened without a valid core profile; " +
                                                    "returning to controller list.",
                                            )
                                            currentScreen = Screen.NATIVE_CONTROLLER_LIST
                                        } else {
                                            val controllerFactory =
                                                com.romm.androidtv.controller.ui.ControllerSettingsViewModel.Factory(
                                                    coreId = selectedControllerCoreId!!,
                                                    profile = profile,
                                                    repository = controllerConfigRepository,
                                                    captureCoordinator = captureCoordinator,
                                                    connectedDevicesProvider = {
                                                        controllerRouter.connectedPhysicalDeviceAssignments().map { (deviceId, slotIndex) ->
                                                            val device = InputDevice.getDevice(deviceId)
                                                            com.romm.androidtv.controller.ui.ConnectedControllerInfo(
                                                                deviceId = deviceId,
                                                                name = device?.name,
                                                                slotIndex = slotIndex,
                                                            )
                                                        }
                                                    },
                                                )
                                            val controllerViewModel:
                                                com.romm.androidtv.controller.ui.ControllerSettingsViewModel =
                                                androidx.lifecycle.viewmodel.compose.viewModel(
                                                    key = "controller-settings-${selectedControllerCoreId}",
                                                    factory = controllerFactory,
                                                )
                                            val controllerSlots by controllerRouter.slotsFlow.collectAsState()
                                            LaunchedEffect(controllerSlots) {
                                                controllerViewModel.refreshConnectedDevices()
                                            }
                                            LaunchedEffect(controllerViewModel) {
                                                controllerRouter.physicalInputActivity.collect {
                                                    controllerViewModel.onControllerActivity(it)
                                                }
                                            }
                                            val uiState by controllerViewModel.uiState.collectAsState()
                                            com.romm.androidtv.controller.ui.ControllerConfigScreen(
                                                state = uiState,
                                                onBack = { currentScreen = Screen.NATIVE_CONTROLLER_LIST },
                                                onSelectTab = controllerViewModel::selectTab,
                                                onAssignController = { playerIndex, deviceId ->
                                                    if (controllerRouter.assignControllerToSlot(playerIndex, deviceId)) {
                                                        persistControllerAssignments()
                                                    }
                                                    controllerViewModel.refreshConnectedDevices()
                                                },
                                                onRowFocused = controllerViewModel::onRowFocused,
                                                onRowSelected = controllerViewModel::onRowSelected,
                                                onCaptureDialogDismiss = controllerViewModel::dismissCaptureDialog,
                                                onCaptureClear = controllerViewModel::clearPendingBinding,
                                                onConflictResolution = controllerViewModel::resolveConflict,
                                                onResetPlayer = controllerViewModel::resetPlayer,
                                                onClearMappingsConfirm = controllerViewModel::confirmClearMappings,
                                                onClearMappingsRequest = controllerViewModel::requestClearMappings,
                                                onClearMappingsCancel = controllerViewModel::cancelClearMappings,
                                                onResetAllConfirm = controllerViewModel::confirmResetAll,
                                                onResetAllRequest = controllerViewModel::requestResetAll,
                                                onResetAllCancel = controllerViewModel::cancelResetAll,
                                            )
                                        }
                                    }
                                    Screen.NATIVE_TOUCH_CONTROLLER_LIST -> {
                                        com.romm.androidtv.controller.ui.ControllerConsoleListScreen(
                                            profiles = com.romm.androidtv.controller.config.CoreControllerProfiles.forApprovedCores(),
                                            title = "On-Screen Controller Settings",
                                            onSelectCore = { coreId ->
                                                selectedControllerCoreId = coreId
                                                currentScreen = Screen.NATIVE_TOUCH_CONTROLLER_EDITOR
                                            },
                                            onBack = { currentScreen = Screen.NATIVE_SETTINGS },
                                        )
                                    }
                                    Screen.NATIVE_TOUCH_CONTROLLER_EDITOR -> {
                                        androidx.compose.runtime.DisposableEffect(Unit) {
                                            val controller = androidx.core.view.WindowCompat.getInsetsController(
                                                window,
                                                window.decorView,
                                            )
                                            controller.systemBarsBehavior =
                                                androidx.core.view.WindowInsetsControllerCompat
                                                    .BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
                                            controller.hide(
                                                androidx.core.view.WindowInsetsCompat.Type.systemBars(),
                                            )
                                            onDispose {
                                                controller.show(
                                                    androidx.core.view.WindowInsetsCompat.Type.systemBars(),
                                                )
                                            }
                                        }
                                        val profile = selectedControllerCoreId?.let {
                                            com.romm.androidtv.controller.config.CoreControllerProfiles.byCoreId(it)
                                        }
                                        if (profile == null) {
                                            currentScreen = Screen.NATIVE_TOUCH_CONTROLLER_LIST
                                        } else {
                                            com.romm.androidtv.emulation.touch.TouchLayoutEditorScreen(
                                                profile = profile,
                                                repository = touchLayoutRepository,
                                                onBack = {
                                                    currentScreen = Screen.NATIVE_TOUCH_CONTROLLER_LIST
                                                },
                                            )
                                        }
                                    }
                                    Screen.NATIVE_BIOS_CONFIGURATION -> {
                                       val biosFactory = when (selectedBiosSystem) {
                                           BiosSystem.SEGA_CD ->
                                               com.romm.androidtv.library.BiosConfigurationViewModel.Factory(segaCdBiosManager)
                                           BiosSystem.PLAYSTATION ->
                                               com.romm.androidtv.library.BiosConfigurationViewModel.Factory(psxBiosManager)
                                       }
                                       val biosViewModel: com.romm.androidtv.library.BiosConfigurationViewModel =
                                           androidx.lifecycle.viewmodel.compose.viewModel(
                                               key = "${selectedBiosSystem.name.lowercase()}-bios-configuration",
                                               factory = biosFactory,
                                           )
                                       com.romm.androidtv.library.ui.BiosConfigurationScreen(
                                           viewModel = biosViewModel,
                                           onBack = { currentScreen = Screen.NATIVE_SETTINGS },
                                       )
                                    }
                                    else -> com.romm.androidtv.library.ui.LibraryScaffold(
                                        current = com.romm.androidtv.library.ui.NavDestination.HOME,
                                        onNavigate = { destination -> currentScreen = destination.toScreen() },
                                        activeDownloadCount = downloadQueueState.activeCount,
                                    ) {
                                        val showStreamableOnHome by settingsRepository.showStreamableGamesFlow.collectAsState()
                                        LaunchedEffect(showStreamableOnHome, streamingConfig) {
                                            if (streamingConfig == null) {
                                                refreshStreamingConfigIfNeeded()
                                                return@LaunchedEffect
                                            }
                                            if (!showStreamableOnHome || streamingConfig?.enabled != true) {
                                                joinableSessions = emptyList()
                                                return@LaunchedEffect
                                            }
                                            while (true) {
                                                refreshJoinableSessionsOnce()
                                                kotlinx.coroutines.delay(10_000L)
                                            }
                                        }
                                        com.romm.androidtv.library.ui.NativeHomeScreen(
                                            viewModel = homeViewModel,
                                            joinableSessions = if (showStreamableOnHome) joinableSessions else emptyList(),
                                            onJoinStream = ::launchJoinStreamingActivity,
                                            onOpenGameDetail = { romId, shelf, viewport ->
                                                pendingGameCardFocusId = null
                                                selectedRomId = romId
                                                gameDetailOriginRomId = romId
                                                gameDetailHomeShelf = shelf
                                                gameDetailHomeShelfViewport = viewport
                                                gameDetailParent = Screen.NATIVE_HOME
                                                currentScreen = Screen.NATIVE_GAME_DETAIL
                                            },
                                            restoreFocusRomId = pendingGameCardFocusId,
                                            restoreFocusShelf = gameDetailHomeShelf,
                                            restoreShelfViewport = gameDetailHomeShelfViewport,
                                            onFocusRestored = {
                                                pendingGameCardFocusId = null
                                                gameDetailHomeShelfViewport = null
                                            },
                                        )
                                    }
                                }
                            }
                        }
                    }
                }
            }
                // Input lock during game preparation + fade-to-black transition into emulation.
                LaunchTransitionOverlay()
            }
        }
    }
    }

    /**
     * Phase 5a: renders the first-run onboarding flow when [OnboardingRoutingPolicy.AppMode]
     * is ONBOARDING. Constructs a fresh [OnboardingViewModel] per onboarding session (keyed by
     * [onboardingSessionId]) so a completed instance is never reused. On
     * [OnboardingEffect.Completed]: syncs cookies best-effort, flips to MAIN, lands in Native
     * Library Home, and refreshes surviving library view models. Home's initial focus is placed
     * by NativeHomeScreen's existing focus behavior.
     */
    @Composable
    private fun OnboardingHost() {
        val onboardingViewModel: OnboardingViewModel = androidx.lifecycle.viewmodel.compose.viewModel(
            key = "onboarding-${onboardingSessionId}",
            factory = OnboardingViewModelFactory(
                validateRommServer = { origin -> authRepository.validateServer(origin) },
                persistValidatedOrigin = { origin -> settingsRepository.persistValidatedOrigin(origin) },
                loginToRomm = { origin, username, password -> authRepository.loginOnboarding(origin, username, password) },
                removeOldestClientToken = { origin -> authRepository.removeOldestClientToken(origin) },
                establishKioskSession = { origin -> authRepository.establishKioskSession(origin) },
                beginQrLogin = { origin -> qrLoginRepository.start(origin) },
                pollQrLogin = { origin, session -> qrLoginRepository.poll(origin, session) },
                initialServerInput = settingsRepository.currentProfile().origin,
                initialStep = onboardingStartStep,
                initialUsername = onboardingStartUsername,
            ),
        )
        activeOnboardingViewModel = onboardingViewModel

        LaunchedEffect(onboardingViewModel) {
            onboardingViewModel.effects.collect { effect ->
                if (effect == OnboardingEffect.Completed) {
                    // 1. Best-effort cookie sync so any served WebView shares the native session.
                    runCatching { authRepository.syncCookiesToWebView(settingsRepository.currentProfile().origin) }
                    // 2–3. Switch to MAIN and land in Native Library Home.
                    onboardingReturnToSettings = false
                    appMode = OnboardingRoutingPolicy.AppMode.MAIN
                    currentScreen = Screen.NATIVE_HOME
                    // 4. Refresh any surviving library view models.
                    libraryRefreshEvents.tryEmit(Unit)
                    // 5. NativeHomeScreen already places initial focus on Home.
                }
            }
        }

        val state by onboardingViewModel.uiState.collectAsState()
        OnboardingScreen(
            state = state,
            onContinue = onboardingViewModel::onContinue,
            onServerChanged = onboardingViewModel::onServerChanged,
            onValidateServer = onboardingViewModel::onValidateServer,
            onUsernameChanged = onboardingViewModel::onUsernameChanged,
            onPasswordChanged = onboardingViewModel::onPasswordChanged,
            onLogin = onboardingViewModel::onLogin,
            onRemoveOldestDeviceAndRetry = onboardingViewModel::onRemoveOldestDeviceAndRetry,
            onRetryQrLogin = onboardingViewModel::onRetryQrLogin,
            onBack = ::handleOnboardingBack,
        )

        DisposableEffect(onboardingViewModel) {
            val observer = LifecycleEventObserver { _, event ->
                when (event) {
                    Lifecycle.Event.ON_STOP -> onboardingViewModel.onQrPollingPaused()
                    Lifecycle.Event.ON_START -> onboardingViewModel.onQrPollingResumed()
                    else -> Unit
                }
            }
            this@MainActivity.lifecycle.addObserver(observer)
            onDispose {
                this@MainActivity.lifecycle.removeObserver(observer)
                if (activeOnboardingViewModel === onboardingViewModel) {
                    activeOnboardingViewModel = null
                }
            }
        }
    }

    /**
     * Phase 5a Back dispatch (spec section 5.4). Welcome finishes the Activity; Server and
     * Credentials delegate to [OnboardingViewModel.onBack], which handles step transitions and
     * password clearing. Called both from the onboarding screen's key handler and the
     * Activity-level Back callback (mutually exclusive in practice).
     */
    private var onboardingReturnToSettings: Boolean = false

    private fun handleOnboardingBack() {
        val vm = activeOnboardingViewModel
        if (vm == null) {
            finish()
            return
        }
        if (onboardingReturnToSettings &&
            vm.uiState.value.step == OnboardingStep.CREDENTIALS &&
            sessionStore.current() != null
        ) {
            onboardingReturnToSettings = false
            appMode = OnboardingRoutingPolicy.AppMode.MAIN
            currentScreen = Screen.NATIVE_HOME
            return
        }
        when (vm.uiState.value.step) {
            OnboardingStep.WELCOME -> finish()
            else -> vm.onBack()
        }
    }

    /**
     * Switches to the onboarding flow with a fresh ViewModel (new session). [startStep]
     * selects the initial step (WELCOME fresh install, SERVER after Settings invalidation,
     * CREDENTIALS after a definitively-invalid bearer token) and [prefillUsername] is the
     * known username to prefill when starting at CREDENTIALS.
     */
    private fun enterOnboarding(
        startStep: OnboardingStep = OnboardingStep.WELCOME,
        prefillUsername: String = "",
    ) {
        onboardingStartStep = startStep
        onboardingStartUsername = prefillUsername
        onboardingSessionId++
        appMode = OnboardingRoutingPolicy.AppMode.ONBOARDING
    }

    /**
     * Routes to onboarding CREDENTIALS with [username] prefilled after a DEFINITIVE token or
     * session failure (spec 5.2.7). Only called after verification confirmed the token is
     * actually invalid — never on transient network/TLS failures or permission-only errors.
     */
    private suspend fun routeToCredentials(username: String?) {
        withContext(Dispatchers.Main) {
            preLaunchState = null
            enterOnboarding(
                startStep = OnboardingStep.CREDENTIALS,
                prefillUsername = username.orEmpty(),
            )
        }
    }

    // Phase B: recover pending journal entries on resume. If EmulationActivity died
    // without delivering a result, the journal's ADOPTED state is replayed idempotently.
    override fun onResume() {
        super.onResume()
        // Phase 5a: do NOT force the sync/emulation lazy chain (emulationResultHandler ->
        // saveSyncCoordinator -> buildBearerAuthClient) while onboarding is active — with
        // empty app data the profile origin is blank and the chain must not run at all.
        // It evaluates lazily only once the app is in MAIN mode with a valid origin.
        if (appMode == OnboardingRoutingPolicy.AppMode.MAIN) {
            emulationResultHandler.recoverPendingSessions()
        }
    }

    override fun onStop() {
        super.onStop()
        // The fade-to-black overlay intentionally stays covering the UI until EmulationActivity
        // actually takes over the screen (MainActivity -> onStop). Clearing it here — rather than
        // right after the launch call — prevents the game detail screen from flashing between the
        // fade completion and the emulator activity fully appearing. If we stopped for any other
        // reason (e.g. user pressed Home mid-preparation), clearing is also the correct behavior.
        pendingNativeLaunch = null
        preLaunchState?.clear()
        preLaunchState = null
    }

    private fun launchEmulationActivity(spec: com.romm.androidtv.emulation.model.LaunchSpec, savePath: String, candidateMetadata: CandidateSaveMetadata?) {
        // Use LaunchSpec.sessionId (UUID) as the authoritative app session ID for ALL correlation.
        val appSessionId = spec.sessionIdString

        // Cache candidate metadata keyed by app session ID for finalization lookup (thread-safe).
        candidateMetadata?.let { meta ->
            emulationResultHandler.cacheCandidateMetadata(appSessionId, meta)
        }

        // Patch journal with core metadata for post-play recovery (syncPostPlay needs coreId/coreBuildRevision).
        try {
            val journalDir = filesDir.resolve("launch_sessions")
            val journal = LaunchSessionJournal(journalDir)
            // Must exist before patchIdentity() can target it — createOrGet() is idempotent,
            // so this is safe even if EmulationActivity's own onCreate() later calls it again
            // for the same session ID.
            journal.createOrGet(appSessionId)
            val coreFinding = com.romm.androidtv.emulation.model.CoreManifest.findById(spec.coreId)
            val coreBuildRevision = coreFinding?.commitSha?.takeIf { it.isNotBlank() }
                ?: coreFinding?.releaseTag?.takeIf { it.isNotBlank() }
            if (coreBuildRevision != null) {
                journal.patchIdentity(appSessionId, SessionDescriptorPatch(
                    romId = spec.romId,
                    romHash = spec.romHash,
                    coreId = spec.coreId,
                    coreBuildRevision = coreBuildRevision,
                    canonicalFileName = spec.serverSaveFileName,
                ))
            }
        } catch (e: Exception) {
            Log.w(TAG, "launchEmulationActivity: failed to patch journal with core metadata", e)
        }

        persistControllerAssignments()
        emulationLauncher.launch(
            Intent(this, com.romm.androidtv.emulation.process.EmulationActivity::class.java).apply {
                putExtra(com.romm.androidtv.emulation.process.EmulationActivity.EXTRA_APP_SESSION_ID, appSessionId)
                putExtra(com.romm.androidtv.emulation.process.EmulationActivity.EXTRA_CORE_ID, spec.coreId)
                putExtra(
                    com.romm.androidtv.emulation.process.EmulationActivity.EXTRA_CONTENT_PATH,
                    spec.contentPath
                )
                putExtra(com.romm.androidtv.emulation.process.EmulationActivity.EXTRA_SAVE_PATH, savePath)
                putExtra(com.romm.androidtv.emulation.process.EmulationActivity.EXTRA_ROM_ID, spec.romId)
                putExtra(
                    com.romm.androidtv.emulation.process.EmulationActivity.EXTRA_ON_SCREEN_CONTROLS_ENABLED,
                    settingsRepository.onScreenGameControlsEnabled(),
                )
                putExtra(
                    com.romm.androidtv.emulation.process.EmulationActivity.EXTRA_TOUCH_CONTROL_HAPTICS_ENABLED,
                    settingsRepository.touchControlHapticsEnabled(),
                )
                putExtra(
                    com.romm.androidtv.emulation.process.EmulationActivity.EXTRA_CONTROLLER_DEVICE_IDS,
                    controllerRouter.assignedPhysicalDeviceIds(),
                )
                putExtra(
                    com.romm.androidtv.emulation.process.EmulationActivity.EXTRA_CONTROLLER_RECONNECT_KEYS,
                    controllerAssignmentStore.loadPreferredReconnectKeys()
                        .map { it.orEmpty() }
                        .toTypedArray(),
                )
                candidateMetadata?.let { CandidateExtras.putIntoIntent(this, it) }
            }
        )
        lifecycleScope.launch(Dispatchers.IO) {
            gameLaunchRecorder.recordLaunch(spec.romId)
        }
    }

    private fun persistControllerAssignments() {
        if (!controllerAssignmentStore.savePreferredReconnectKeys(
                controllerRouter.preferredSlotReconnectKeys(),
            )
        ) {
            Log.w(TAG, "Failed to persist controller port assignments")
        }
    }

    private fun refreshStreamingConfigIfNeeded() {
        val session = sessionStore.current() ?: return
        if (session.kioskMode) {
            streamingConfig = null
            streamingConfigOrigin = null
            streamingConfigFlow.value = null
            return
        }
        val origin = session.origin
        if (streamingConfigOrigin == origin && streamingConfig != null) return
        lifecycleScope.launch(Dispatchers.IO) {
            val res = com.romm.androidtv.romm.RommStreamingApi.fetchConfig(nativeOkHttpClient, origin)
            Log.i(TAG, "refreshStreamingConfigIfNeeded: origin=$origin res=$res")
            when (res) {
                is com.romm.androidtv.romm.StreamingConfigResult.Success -> {
                    withContext(Dispatchers.Main) {
                        streamingConfigOrigin = origin
                        streamingConfig = res.config
                        streamingConfigFlow.value = res.config
                    }
                }
                is com.romm.androidtv.romm.StreamingConfigResult.Failure -> {
                    Log.w(TAG, "refreshStreamingConfigIfNeeded: failed error=${res.error} code=${res.httpCode}")
                }
            }
        }
    }

    private fun launchStreamingActivity(
        romId: Long,
        romTitle: String,
        container: com.romm.androidtv.romm.StreamingContainerConfig,
        multiplayer: Boolean = false,
    ) {
        val origin = sessionStore.current()?.origin ?: return
        val choice = chosenStreamChoices[romId] ?: com.romm.androidtv.romm.StreamResumeChoice.Latest
        chosenStreamChoices = chosenStreamChoices - romId
        val intent = com.romm.androidtv.streaming.StreamingActivity.createIntent(
            context = this,
            origin = origin,
            romId = romId,
            romTitle = romTitle,
            container = container,
            stateId = (choice as? com.romm.androidtv.romm.StreamResumeChoice.State)?.stateId,
            saveId = (choice as? com.romm.androidtv.romm.StreamResumeChoice.Save)?.saveId,
            startFresh = choice is com.romm.androidtv.romm.StreamResumeChoice.Fresh,
            multiplayer = multiplayer,
        )
        startActivity(intent)
    }

    private suspend fun refreshJoinableSessionsOnce() {
        val session = sessionStore.current() ?: run {
            joinableSessions = emptyList()
            return
        }
        if (session.kioskMode || !settingsRepository.showStreamableGames()) {
            joinableSessions = emptyList()
            return
        }
        val res = withContext(Dispatchers.IO) {
            com.romm.androidtv.romm.RommStreamingApi.fetchJoinableSessions(
                nativeOkHttpClient,
                session.origin,
            )
        }
        if (res is com.romm.androidtv.romm.JoinableSessionsResult.Success) {
            joinableSessions = res.sessions
        } else if (res is com.romm.androidtv.romm.JoinableSessionsResult.Failure) {
            Log.w(TAG, "refreshJoinableSessionsOnce: failed error=${res.error} code=${res.httpCode}")
        }
    }

    private fun launchJoinStreamingActivity(session: com.romm.androidtv.romm.JoinableStreamSession) {
        val origin = sessionStore.current()?.origin ?: return
        val intent = com.romm.androidtv.streaming.StreamingActivity.createJoinIntent(
            context = this,
            origin = origin,
            session = session,
        )
        startActivity(intent)
    }

    /**
     * Phase B: handles the ActivityResult from EmulationActivity. Delegates to [EmulationResultHandler]
     * which provides per-session serialization and thread-safe candidate metadata caching.
     */
    private fun handleEmulationActivityResult(result: androidx.activity.result.ActivityResult) {
        val data = result.data ?: return
        if (data.hasExtra(com.romm.androidtv.emulation.process.EmulationActivity.EXTRA_ON_SCREEN_CONTROLS_ENABLED)) {
            settingsRepository.setOnScreenGameControlsEnabled(
                data.getBooleanExtra(
                    com.romm.androidtv.emulation.process.EmulationActivity.EXTRA_ON_SCREEN_CONTROLS_ENABLED,
                    true,
                ),
            )
        }
        if (data.hasExtra(com.romm.androidtv.emulation.process.EmulationActivity.EXTRA_TOUCH_CONTROL_HAPTICS_ENABLED)) {
            settingsRepository.setTouchControlHapticsEnabled(
                data.getBooleanExtra(
                    com.romm.androidtv.emulation.process.EmulationActivity.EXTRA_TOUCH_CONTROL_HAPTICS_ENABLED,
                    false,
                ),
            )
        }
        data.getStringArrayExtra(
            com.romm.androidtv.emulation.process.EmulationActivity.EXTRA_CONTROLLER_RECONNECT_KEYS,
        )?.let { keys ->
            val restored = keys.map { it.ifEmpty { null } }
            controllerRouter.restorePreferredSlotAssignments(restored)
            controllerAssignmentStore.savePreferredReconnectKeys(restored)
        }
        val sessionId = data.getStringExtra("session_id") ?: return

        when (result.resultCode) {
            android.app.Activity.RESULT_OK -> {
                val checkpointedPath = data.getStringExtra("checkpointed_save_path")
                val checkpointedHash = data.getStringExtra("checkpointed_save_hash")
                val resultRomId = data.getLongExtra("rom_id", -1L)

                lifecycleScope.launch {
                    emulationResultHandler.handleEmulationResult(
                        sessionId = sessionId,
                        resultCode = android.app.Activity.RESULT_OK,
                        checkpointedPath = checkpointedPath,
                        checkpointedHash = checkpointedHash,
                        resultRomId = resultRomId,
                    )
                    // Refresh Continue Playing immediately rather than waiting for the next
                    // cold app start — see continuePlayingRefreshTick's doc comment.
                    continuePlayingRefreshTick++
                }
            }
            android.app.Activity.RESULT_CANCELED -> {
                Log.w(TAG, "handleEmulationActivityResult: cancelled for session $sessionId")
                emulationResultHandler.removeCandidateMetadata(sessionId)
            }
        }
    }

    // ---- Native Library Play button: stage → sync negotiate → launch or overlay ----

    /**
     * Entry point invoked by GameDetailScreen's Play button in the Native Library flow.
     * Stages the ROM, pre-launch-syncs saves, and either launches EmulationActivity
     * or shows a conflict/quarantine overlay. Does NOT wire served RomM WebView;
     * does NOT change PlaybackBackendPolicy.
     *
     * Duplicate-entry guard: if current [preLaunchState] for the same [romId] is already
     * staging, this call returns immediately — repeated clicks cannot launch multiple pipelines.
     * On failure, clears staging then sets error (recomposition-safe order).
     * On success, proceeds to activity launch and clears preLaunchState.
     * Until the game is in place, [cancelStaging] stops it.
     */
    private fun nativeLibraryOnPlay(romId: Long) {
        // Duplicate-entry guard: reject if same romId is already staging.
        val existing = preLaunchState
        if (existing != null && existing.matchesScope(romId, existing.sessionId) && existing.isStaging) {
            Log.d(DIAG_TAG, "MainActivity.nativeLibraryOnPlay: duplicate rejected")
            return
        }

        Log.d(DIAG_TAG, "MainActivity.nativeLibraryOnPlay: entered romId=$romId")
        // Clear old error on retry; set staging BEFORE async work so UI recomposes.
        val state = com.romm.androidtv.library.ui.SavePreLaunchState(romId = romId)
            .apply {
                isStaging = true
                isCancellable = true
            }
        preLaunchState = state
        stagingJob = lifecycleScope.launch {
            try {
                downloadQueue.awaitIfDownloadingOrCancelQueued(romId)
                var shownMegabytes = 0L
                val outcome = romRepository.stageForLaunch(romId) { bytes, total ->
                    // Called for every buffer read, and once with everything for a game that is
                    // already here. Neither is worth a redraw.
                    val megabytes = bytes / BYTES_PER_MEGABYTE
                    if (megabytes != shownMegabytes && bytes != total) {
                        shownMegabytes = megabytes
                        runOnUiThread {
                            if (state.isCancellable) {
                                state.download = com.romm.androidtv.library.RomDownloadStatus.Downloading(bytes, total)
                            }
                        }
                    }
                }
                state.finishDownload()
                if (outcome is com.romm.androidtv.romm.StagingOutcome.Success) {
                    cacheRefreshTick++
                    // Keep the guard active through BIOS staging and save negotiation.
                    launchStagedRomNativeLibrary(outcome)
                } else {
                    withContext(Dispatchers.Main) {
                        // Failure transition: clear staging FIRST, then set error.
                        // Order matters: Compose recomposes on each mutableStateOf write,
                        // so clearing staging first removes "Preparing…" before error appears.
                        state.isStaging = false
                        state.errorMessage = StagingOutcomeMessage.toUserMessage(outcome)
                    }
                }

            } catch (e: CancellationException) {
                throw e
            } catch (t: Throwable) {
                withContext(Dispatchers.Main) {
                    state.finishDownload()
                    state.isStaging = false
                    state.errorMessage = "Launch preparation failed: ${t.message}"
                }
            }
        }
    }

    /**
     * Stops a launch started by [nativeLibraryOnPlay] and returns to the game's page, unless the game
     * is already in place. A download the user had queued separately goes on.
     */
    private fun cancelStaging() {
        val state = preLaunchState ?: return
        if (!state.isCancellable) return
        Log.d(DIAG_TAG, "MainActivity.cancelStaging: romId=${state.romId}")
        stagingJob?.cancel()
        stagingJob = null
        state.clear()
        preLaunchState = null
    }

    private fun checkRequiredBiosAvailability(platformSlug: String) {
        requiredBiosState = com.romm.androidtv.library.ui.RequiredBiosState.Checking
        lifecycleScope.launch {
            requiredBiosState = when (platformSlug) {
                "segacd" -> when (val availability = segaCdBiosManager.checkAvailability()) {
                com.romm.androidtv.romm.SegaCdBiosManager.Availability.Ready ->
                    com.romm.androidtv.library.ui.RequiredBiosState.Ready
                com.romm.androidtv.romm.SegaCdBiosManager.Availability.Missing ->
                    com.romm.androidtv.library.ui.RequiredBiosState.Missing
                com.romm.androidtv.romm.SegaCdBiosManager.Availability.NeedsManualSelection ->
                    com.romm.androidtv.library.ui.RequiredBiosState.UnverifiedAvailable
                com.romm.androidtv.romm.SegaCdBiosManager.Availability.AuthExpired ->
                    com.romm.androidtv.library.ui.RequiredBiosState.Error(
                        "Session expired. Log in again to check for BIOS files.",
                    )
                is com.romm.androidtv.romm.SegaCdBiosManager.Availability.Error ->
                    com.romm.androidtv.library.ui.RequiredBiosState.Error(
                        "Couldn't check BIOS files (${availability.message.lowercase().replace('_', ' ')}).",
                    )
                }
                "psx" -> when (val availability = psxBiosManager.checkAvailability()) {
                    com.romm.androidtv.romm.PsxBiosManager.Availability.Ready ->
                        com.romm.androidtv.library.ui.RequiredBiosState.Ready
                    com.romm.androidtv.romm.PsxBiosManager.Availability.Missing ->
                        com.romm.androidtv.library.ui.RequiredBiosState.Missing
                    com.romm.androidtv.romm.PsxBiosManager.Availability.NeedsManualSelection ->
                        com.romm.androidtv.library.ui.RequiredBiosState.UnverifiedAvailable
                    com.romm.androidtv.romm.PsxBiosManager.Availability.AuthExpired ->
                        com.romm.androidtv.library.ui.RequiredBiosState.Error(
                            "Session expired. Log in again to check for BIOS files.",
                        )
                    is com.romm.androidtv.romm.PsxBiosManager.Availability.Error ->
                        com.romm.androidtv.library.ui.RequiredBiosState.Error(
                            "Couldn't check BIOS files (${availability.message.lowercase().replace('_', ' ')}).",
                        )
                }
                else -> com.romm.androidtv.library.ui.RequiredBiosState.Ready
            }
        }
    }

    /**
     * Entry point invoked by GameDetailScreen's "Choose Save" affordance. Stages the ROM (needed
     * for its LaunchSpec — content path, coreId, romHash — used later if the user picks a save),
     * then lists every server save for the ROM (all cores/devices; SRAM saves are cross-core
     * compatible for the same platform, so no core filter is applied). Does not download or
     * adopt anything yet — selecting a row is handled by [nativeLibraryOnChooseSaveSelected].
     */
    private fun nativeLibraryOnChooseSave(romId: Long) {
        Log.d(DIAG_TAG, "MainActivity.nativeLibraryOnChooseSave: entered romId=$romId")
        savePickerState = com.romm.androidtv.library.ui.SavePickerState.Loading
        savePickerStagedOutcome = null
        currentScreen = Screen.NATIVE_SAVE_PICKER

        lifecycleScope.launch {
            try {
                val detail = libraryRepository.fetchRomDetail(romId)
                val romDetail = (detail as? com.romm.androidtv.library.LibraryResult.Success)?.data
                val romTitle = romDetail?.title ?: "Game #$romId"
                val platformSlug = romDetail?.platformSlug.orEmpty()
                val isLocallyPlayable = platformSlug.isNotBlank() &&
                    com.romm.androidtv.library.isPlatformNativelySupported(platformSlug)
                val activeStreamingCfg = if (settingsRepository.showStreamableGamesFlow.value) streamingConfig else null
                val streamContainer = activeStreamingCfg?.containerForPlatform(platformSlug)
                val canStream = streamContainer != null
                val isStreamOnly = canStream && !isLocallyPlayable
                val currentChoice = chosenStreamChoices[romId] ?: com.romm.androidtv.romm.StreamResumeChoice.Latest

                if (isLocallyPlayable) {
                    val stagingOutcome = romRepository.stageForLaunch(romId)
                    if (stagingOutcome !is com.romm.androidtv.romm.StagingOutcome.Success) {
                        withContext(Dispatchers.Main) {
                            savePickerState = com.romm.androidtv.library.ui.SavePickerState.Error(
                                StagingOutcomeMessage.toUserMessage(stagingOutcome)
                            )
                        }
                        return@launch
                    }
                    savePickerStagedOutcome = stagingOutcome
                }

                val streamStates = if (canStream) {
                    val origin = sessionStore.current()?.origin
                    if (origin != null) {
                        when (
                            val stRes = withContext(Dispatchers.IO) {
                                com.romm.androidtv.romm.RommStreamingApi.listPickableStates(nativeOkHttpClient, origin, romId)
                            }
                        ) {
                            is com.romm.androidtv.romm.StreamStateListResult.Success -> {
                                val selectedStateId = (currentChoice as? com.romm.androidtv.romm.StreamResumeChoice.State)?.stateId
                                val defaultStateId = selectedStateId?.takeIf { id ->
                                    stRes.states.any { it.stateId == id }
                                }
                                stRes.states.map { st ->
                                    com.romm.androidtv.library.ui.StreamStatePickerEntryUiModel(
                                        stateId = st.stateId,
                                        fileName = st.fileName,
                                        emulator = st.emulator,
                                        sizeText = st.fileSizeBytes?.let {
                                            com.romm.androidtv.library.ui.ConflictResolutionMapper.formatSize(it)
                                        },
                                        updatedAtText = com.romm.androidtv.library.ui.ConflictResolutionMapper.formatInstant(
                                            st.updatedAt?.toEpochMilli()
                                        ),
                                        isDefaultSelection = st.stateId == defaultStateId,
                                        isFavorite = st.isFavorite,
                                        labels = st.labels,
                                    )
                                }
                            }
                            is com.romm.androidtv.romm.StreamStateListResult.Failure -> emptyList()
                        }
                    } else {
                        emptyList()
                    }
                } else {
                    emptyList()
                }

                // Multi-disc game files: every sibling ROM is another disc of the same game
                // (e.g. PS1 .bin/.cue per disc). Their server saves are offered too so a save
                // made on one disc can be loaded into another (multi-disc save compatibility);
                // adopting one works identically to a same-disc pick because adoptChosenSave
                // downloads by server saveId into this disc's scope. The current ROM's own id is
                // excluded from the sibling set.
                val siblingRoms = romDetail?.siblingRoms?.filter { it.id != romId }.orEmpty()

                when (val listResult = saveSyncCoordinator.listSavesForRom(romId)) {
                    is com.romm.androidtv.romm.SaveListResult.Success -> {
                        val sortedSaves = buildList {
                            // Every save for the launched ROM regardless of core — SRAM saves are
                            // cross-core compatible for the same platform (e.g. a sameboy save loads
                            // fine under gambatte), so filtering by coreId would hide valid choices.
                            addAll(listResult.saves.map { save -> save to (null as String?) })
                            siblingRoms.forEach { sibling ->
                                val sourceLabel = sibling.fileName.ifBlank { "Game File #${sibling.id}" }
                                when (val siblingResult = saveSyncCoordinator.listSavesForRom(sibling.id)) {
                                    is com.romm.androidtv.romm.SaveListResult.Success ->
                                        addAll(siblingResult.saves.map { save -> save to sourceLabel })
                                    is com.romm.androidtv.romm.SaveListResult.Failure ->
                                        Log.d(DIAG_TAG, "nativeLibraryOnChooseSave: sibling ${sibling.id} save list failed (${siblingResult.error}); skipping")
                                }
                            }
                        }
                            .sortedByDescending { (save, _) -> save.updatedAt }
                        val defaultSaveId = sortedSaves
                            .firstOrNull { (_, sourceFileLabel) -> sourceFileLabel == null }
                            ?.first
                            ?.saveId
                        val entries = sortedSaves
                            // Shows every save for this game regardless of which core produced it —
                            // SRAM saves are cross-core compatible for the same platform.
                            .map { (save, sourceFileLabel) ->
                                com.romm.androidtv.library.ui.SavePickerEntryUiModel(
                                    saveId = save.saveId,
                                    fileName = save.fileName,
                                    coreId = save.emulator,
                                    sizeText = com.romm.androidtv.library.ui.ConflictResolutionMapper.formatSize(save.fileSizeBytes),
                                    updatedAtText = com.romm.androidtv.library.ui.ConflictResolutionMapper.formatInstant(
                                        save.updatedAt?.toEpochMilli()
                                    ),
                                    isDefaultSelection = save.saveId == defaultSaveId,
                                    contentHash = save.contentHash,
                                    sourceFileLabel = sourceFileLabel,
                                    slot = save.slot,
                                    isFavorite = save.isFavorite,
                                    labels = save.labels,
                                )
                            }

                        val availableSlots = buildList {
                            sessionStore.current()?.origin?.let { origin ->
                                val summary = withContext(Dispatchers.IO) {
                                    com.romm.androidtv.romm.RommSyncApi.fetchSaveSummary(nativeOkHttpClient, origin, romId)
                                }
                                if (summary is com.romm.androidtv.romm.SaveSummaryResult.Success) {
                                    addAll(summary.summary.slots.mapNotNull { it.slot?.takeIf(String::isNotBlank) })
                                }
                            }
                            addAll(entries.mapNotNull { it.slot?.takeIf(String::isNotBlank) })
                        }.distinct()

                        withContext(Dispatchers.Main) {
                            savePickerState = com.romm.androidtv.library.ui.SavePickerState.Loaded(
                                com.romm.androidtv.library.ui.SavePickerUiModel(
                                    romTitle = romTitle,
                                    entries = entries,
                                    availableSlots = availableSlots,
                                    streamStates = streamStates,
                                    canStream = canStream,
                                    isStreamOnly = isStreamOnly,
                                    streamSupportsSavePicker = streamContainer?.supportsSavePicker == true,
                                    currentStreamChoice = currentChoice,
                                )
                            )
                        }
                    }
                    is com.romm.androidtv.romm.SaveListResult.Failure -> {
                        withContext(Dispatchers.Main) {
                            if (isStreamOnly) {
                                savePickerState = com.romm.androidtv.library.ui.SavePickerState.Loaded(
                                    com.romm.androidtv.library.ui.SavePickerUiModel(
                                        romTitle = romTitle,
                                        entries = emptyList(),
                                        availableSlots = emptyList(),
                                        streamStates = streamStates,
                                        canStream = true,
                                        isStreamOnly = true,
                                        streamSupportsSavePicker = streamContainer?.supportsSavePicker == true,
                                        currentStreamChoice = currentChoice,
                                    )
                                )
                            } else {
                                savePickerState = com.romm.androidtv.library.ui.SavePickerState.Error(
                                    listResult.error.name.lowercase().replace('_', ' '),
                                )
                            }
                        }
                    }
                }
            } catch (t: Throwable) {
                withContext(Dispatchers.Main) {
                    savePickerState = com.romm.androidtv.library.ui.SavePickerState.Error(
                        "Failed to load saves: ${t.message}"
                    )
                }
            }
        }
    }

    /**
     * Handles the user picking one entry in the save picker: returns to the game detail screen
     * immediately (matching the ordinary Play flow's screen state) and downloads+adopts the
     * chosen save via [SaveLaunchOrchestrator.prepareWithChosenSave], then dispatches the result
     * exactly like an ordinary launch — Ready launches EmulationActivity, Quarantined/Conflict
     * show their existing overlays, Failed/AuthExpired surface as an error/auth-expired state.
     */
    private fun nativeLibraryOnChooseSaveSelected(entry: com.romm.androidtv.library.ui.SavePickerEntryUiModel) {
        val outcome = savePickerStagedOutcome
        if (outcome == null) {
            // Stream-only ROM with supports_save_picker: record the chosen save for the next stream launch.
            selectedRomId?.let { id ->
                chosenStreamChoices = chosenStreamChoices + (
                    id to com.romm.androidtv.romm.StreamResumeChoice.Save(entry.saveId, entry.fileName)
                )
            }
            savePickerState = null
            currentScreen = Screen.NATIVE_GAME_DETAIL
            return
        }
        val targetSlot = entry.slot?.takeIf { it.isNotBlank() } ?: SavePathPolicy.AUTOSAVE_SLOT
        val spec = outcome.launchSpec.copy(saveSlot = targetSlot)
        Log.d(DIAG_TAG, "MainActivity.nativeLibraryOnChooseSaveSelected: romId=${spec.romId} chosenSaveId=${entry.saveId} slot=$targetSlot")

        savePickerState = null
        savePickerStagedOutcome = null
        currentScreen = Screen.NATIVE_GAME_DETAIL

        val session = sessionStore.current()
        val serverKey = session?.origin?.let { extractServerKey(it) } ?: "unknown-server"
        val userKey = session?.username ?: "unknown-user"
        val savePath = SavePathPolicy.slotSramPath(
            filesDir = filesDir,
            serverKey = serverKey,
            userKey = userKey,
            romId = spec.romId,
            romHash = spec.romHash,
            slot = targetSlot,
        )

        preLaunchState = com.romm.androidtv.library.ui.SavePreLaunchState(romId = spec.romId)
            .apply { isStaging = true }

        lifecycleScope.launch {
            val requiredBios = when (spec.platformSlug) {
                "segacd" -> segaCdBiosManager.prepareForLaunch(filesDir.resolve("system")) to "Sega CD"
                "psx" -> psxBiosManager.prepareForLaunch(filesDir.resolve("system")) to "PlayStation"
                else -> null
            }
            if (requiredBios != null && requiredBios.first !is
                com.romm.androidtv.romm.FirmwareStagingOutcome.Success
            ) {
                withContext(Dispatchers.Main) {
                    preLaunchState = com.romm.androidtv.library.ui.SavePreLaunchState(
                        romId = spec.romId,
                        romHash = spec.romHash,
                    ).apply {
                        isStaging = false
                        errorMessage = biosStagingError(requiredBios.first, requiredBios.second)
                    }
                }
                return@launch
            }

            val knownSramSize = session?.let { sess ->
                saveSyncCoordinator.findSaveReplicaByScope(
                    serverKey = extractServerKey(sess.origin),
                    userKey = sess.username ?: "",
                    romId = spec.romId,
                    romHash = spec.romHash,
                    slot = targetSlot,
                )?.expectedSramSizeBytes
            }
            val preparation = saveLaunchOrchestrator.prepareWithChosenSave(
                romId = spec.romId,
                romHash = spec.romHash,
                coreId = spec.coreId,
                expectedSramSizeBytes = knownSramSize,
                chosenSaveId = entry.saveId,
                chosenSaveEmulator = entry.coreId,
                chosenSaveContentHash = entry.contentHash,
                slot = targetSlot,
            )
            dispatchPreparationResult(preparation, spec, savePath)
        }
    }

    /**
     * Launches the staged ROM using a specific RomM save slot (e.g. "slot-1", "slot-2",
     * or "autosave"), syncing and saving exclusively against that slot.
     */
    private fun nativeLibraryOnPlayInSlot(slot: String) {
        val outcome = savePickerStagedOutcome ?: return
        val normalizedSlot = slot.trim().ifBlank { SavePathPolicy.AUTOSAVE_SLOT }
        val spec = outcome.launchSpec.copy(saveSlot = normalizedSlot)
        Log.d(DIAG_TAG, "MainActivity.nativeLibraryOnPlayInSlot: romId=${spec.romId} slot=$normalizedSlot")

        savePickerState = null
        savePickerStagedOutcome = null
        currentScreen = Screen.NATIVE_GAME_DETAIL

        val session = sessionStore.current()
        val serverKey = session?.origin?.let { extractServerKey(it) } ?: "unknown-server"
        val userKey = session?.username ?: "unknown-user"
        val savePath = SavePathPolicy.slotSramPath(
            filesDir = filesDir,
            serverKey = serverKey,
            userKey = userKey,
            romId = spec.romId,
            romHash = spec.romHash,
            slot = normalizedSlot,
        )

        preLaunchState = com.romm.androidtv.library.ui.SavePreLaunchState(romId = spec.romId)
            .apply { isStaging = true }

        lifecycleScope.launch {
            val requiredBios = when (spec.platformSlug) {
                "segacd" -> segaCdBiosManager.prepareForLaunch(filesDir.resolve("system")) to "Sega CD"
                "psx" -> psxBiosManager.prepareForLaunch(filesDir.resolve("system")) to "PlayStation"
                else -> null
            }
            if (requiredBios != null && requiredBios.first !is
                com.romm.androidtv.romm.FirmwareStagingOutcome.Success
            ) {
                withContext(Dispatchers.Main) {
                    preLaunchState = com.romm.androidtv.library.ui.SavePreLaunchState(
                        romId = spec.romId,
                        romHash = spec.romHash,
                    ).apply {
                        isStaging = false
                        errorMessage = biosStagingError(requiredBios.first, requiredBios.second)
                    }
                }
                return@launch
            }

            val knownSramSize = session?.let { sess ->
                saveSyncCoordinator.findSaveReplicaByScope(
                    serverKey = extractServerKey(sess.origin),
                    userKey = sess.username ?: "",
                    romId = spec.romId,
                    romHash = spec.romHash,
                    slot = normalizedSlot,
                )?.expectedSramSizeBytes
            }
            val preparation = saveLaunchOrchestrator.prepare(
                romId = spec.romId,
                romHash = spec.romHash,
                coreId = spec.coreId,
                coreBuildRevision = "",
                expectedSramSizeBytes = knownSramSize,
                fileName = spec.serverSaveFileName,
                slot = normalizedSlot,
            )
            dispatchPreparationResult(preparation, spec, savePath)
        }
    }

    /**
     * Entry point invoked by GameDetailScreen's "Choose Version" affordance. Fetches this ROM's
     * detail (for its title + sibling list) and builds the version-picker's entries from the
     * current rom plus each [com.romm.androidtv.library.SiblingRomInfo] — no staging happens
     * here, unlike [nativeLibraryOnChooseSave]: picking a version just re-scopes the game detail
     * screen to whichever rom ID the user selects (see [nativeLibraryOnVersionSelected]).
     */
    private fun nativeLibraryOnChooseVersion(romId: Long) {
        Log.d(DIAG_TAG, "MainActivity.nativeLibraryOnChooseVersion: entered romId=$romId")
        versionPickerState = com.romm.androidtv.library.ui.VersionPickerState.Loading
        currentScreen = Screen.NATIVE_VERSION_PICKER

        lifecycleScope.launch {
            when (val result = libraryRepository.fetchRomDetail(romId)) {
                is com.romm.androidtv.library.LibraryResult.Success -> {
                    val rom = result.data
                    val entries = buildList {
                        add(
                            com.romm.androidtv.library.ui.VersionPickerEntryUiModel(
                                romId = rom.id,
                                fileName = rom.fileName.ifBlank { rom.title },
                                isCurrentVersion = true,
                                isMainSibling = rom.siblingRoms.none { it.isMainSibling },
                            ),
                        )
                        rom.siblingRoms.forEach { sibling ->
                            add(
                                com.romm.androidtv.library.ui.VersionPickerEntryUiModel(
                                    romId = sibling.id,
                                    fileName = sibling.fileName.ifBlank { sibling.title },
                                    isCurrentVersion = false,
                                    isMainSibling = sibling.isMainSibling,
                                ),
                            )
                        }
                    }
                    withContext(Dispatchers.Main) {
                        versionPickerState = com.romm.androidtv.library.ui.VersionPickerState.Loaded(
                            com.romm.androidtv.library.ui.VersionPickerUiModel(gameTitle = rom.title, entries = entries)
                        )
                    }
                }
                is com.romm.androidtv.library.LibraryResult.Failure -> {
                    withContext(Dispatchers.Main) {
                        versionPickerState = com.romm.androidtv.library.ui.VersionPickerState.Error(
                            result.error.name.lowercase().replace('_', ' ')
                        )
                    }
                }
            }
        }
    }

    /**
     * Handles the user picking one entry in the version picker: switches the game detail screen
     * to the chosen rom (so Back behaves like an ordinary detail visit) and lets the user press
     * Play there when ready, exactly as if they'd navigated to that version's own detail screen
     * directly — unlike the save picker, choosing a version does NOT auto-launch.
     */
    private fun nativeLibraryOnVersionSelected(entry: com.romm.androidtv.library.ui.VersionPickerEntryUiModel) {
        Log.d(DIAG_TAG, "MainActivity.nativeLibraryOnVersionSelected: romId=${entry.romId}")
        versionPickerState = null
        selectedRomId = entry.romId
        currentScreen = Screen.NATIVE_GAME_DETAIL
    }

    private fun biosStagingError(
        outcome: com.romm.androidtv.romm.FirmwareStagingOutcome,
        systemName: String,
    ): String = when (outcome) {
        com.romm.androidtv.romm.FirmwareStagingOutcome.AuthExpired ->
            "Session expired while downloading the $systemName BIOS."
        is com.romm.androidtv.romm.FirmwareStagingOutcome.InsufficientSpace ->
            "Not enough storage to download the $systemName BIOS."
        is com.romm.androidtv.romm.FirmwareStagingOutcome.CorruptedDownload ->
            "The $systemName BIOS download failed verification."
        is com.romm.androidtv.romm.FirmwareStagingOutcome.Missing ->
            "Missing BIOS files on server. Please contact your RomM administrator."
        is com.romm.androidtv.romm.FirmwareStagingOutcome.NetworkError ->
            "Couldn't download the $systemName BIOS (${outcome.message})."
        is com.romm.androidtv.romm.FirmwareStagingOutcome.Success -> ""
    }

    /**
     * Dispatches a [SaveLaunchOrchestrator.PreparationResult] into UI state or activity launch.
     * This is the shared dispatcher used by both initial preparation and post-reconciliation retry.
     */
    private suspend fun dispatchPreparationResult(
        preparation: SaveLaunchOrchestrator.PreparationResult,
        spec: com.romm.androidtv.emulation.model.LaunchSpec,
        savePath: String,
    ) {
        when (preparation) {
            is SaveLaunchOrchestrator.PreparationResult.Ready -> {
                // Hold the launch until the fade-to-black transition completes (see
                // LaunchTransitionOverlay), which performs the actual activity launch.
                pendingNativeLaunch = com.romm.androidtv.emulation.model.PendingNativeLaunch(
                    spec = spec,
                    savePath = savePath,
                    candidateMetadata = preparation.candidateMetadata,
                )
            }
            is SaveLaunchOrchestrator.PreparationResult.Conflict -> {
                handleConflictPreparation(preparation, spec)
            }
            is SaveLaunchOrchestrator.PreparationResult.Quarantined -> {
                handleQuarantinePreparation(preparation, spec)
            }
            is SaveLaunchOrchestrator.PreparationResult.AuthExpired -> {
                // Retry path: do NOT recurse into another reconciliation; treat as terminal failure.
                Log.d(DIAG_TAG, "MainActivity.dispatchPrepResult: authExpired terminal")
                withContext(Dispatchers.Main) {
                    preLaunchState = com.romm.androidtv.library.ui.SavePreLaunchState(romId = spec.romId, romHash = spec.romHash)
                        .apply { isAuthExpired = true }
                }
            }
            is SaveLaunchOrchestrator.PreparationResult.OfflineLocal -> {
                // Server unreachable/unhealthy but a valid durable local save exists — launch with it.
                // The save stays queued (NEGOTIATE_AND_SYNC PENDING) and will sync when the server is back.
                Log.d(DIAG_TAG, "MainActivity.dispatchPrepResult: offline-local launch (${preparation.reason})")
                pendingNativeLaunch = com.romm.androidtv.emulation.model.PendingNativeLaunch(
                    spec = spec,
                    savePath = savePath,
                    candidateMetadata = null,
                )
            }
            is SaveLaunchOrchestrator.PreparationResult.Failed -> {
                withContext(Dispatchers.Main) {
                    preLaunchState = com.romm.androidtv.library.ui.SavePreLaunchState(romId = spec.romId, romHash = spec.romHash)
                        .apply { errorMessage = preparation.reason }
                }
            }
        }
    }

    /** Routes a Conflict preparation result into the conflict-resolution overlay. */
    private suspend fun handleConflictPreparation(
        preparation: SaveLaunchOrchestrator.PreparationResult.Conflict,
        spec: com.romm.androidtv.emulation.model.LaunchSpec,
    ) {
        val sess = sessionStore.current()
        val sessUsername = sess?.username
        if (sess != null && sessUsername != null) {
            val sk = extractServerKey(sess.origin)
            val localEntity = saveSyncCoordinator.findSaveReplicaByScope(
                serverKey = sk,
                userKey = sessUsername,
                romId = spec.romId,
                romHash = spec.romHash,
                slot = SavePathPolicy.AUTOSAVE_SLOT,
            )
            if (localEntity != null) {
                val uiModel = com.romm.androidtv.library.ui.ConflictResolutionMapper.mapConflict(localEntity, preparation.operation)
                withContext(Dispatchers.Main) {
                    preLaunchState = com.romm.androidtv.library.ui.SavePreLaunchState(
                        romId = spec.romId, sessionId = preparation.sessionId, romHash = spec.romHash,
                    ).apply {
                        conflictModel = uiModel
                        conflictOperation = preparation.operation
                    }
                    selectedRomId = spec.romId
                    currentScreen = Screen.NATIVE_CONFLICT
                }
            } else {
                withContext(Dispatchers.Main) {
                    preLaunchState = com.romm.androidtv.library.ui.SavePreLaunchState(romId = spec.romId, romHash = spec.romHash)
                        .apply { errorMessage = "No local save replica found for ROM ${spec.romId}." }
                }
            }
        } else {
            withContext(Dispatchers.Main) {
                preLaunchState = com.romm.androidtv.library.ui.SavePreLaunchState(romId = spec.romId, romHash = spec.romHash)
                    .apply { errorMessage = "No active session; cannot resolve conflict." }
            }
        }
    }

    /** Routes a Quarantined preparation result into the quarantine overlay. */
    private suspend fun handleQuarantinePreparation(
        preparation: SaveLaunchOrchestrator.PreparationResult.Quarantined,
        spec: com.romm.androidtv.emulation.model.LaunchSpec,
    ) {
        val uiModel = com.romm.androidtv.library.ui.ConflictResolutionMapper.mapQuarantine(
            reason = preparation.reason,
            quarantinedPath = preparation.quarantinedPath,
            localEntity = null,
        )
        withContext(Dispatchers.Main) {
            preLaunchState = com.romm.androidtv.library.ui.SavePreLaunchState(romId = spec.romId, romHash = spec.romHash)
                .apply { quarantineModel = uiModel }
            selectedRomId = spec.romId
            currentScreen = Screen.NATIVE_QUARANTINE
        }
    }

    /**
     * Launch-staged-ROM path for Native Library (conflict/quarantine → overlay).
     * Uses [SaveLaunchOrchestrator] for shared pre-launch preparation logic.
     */
    private fun launchStagedRomNativeLibrary(outcome: com.romm.androidtv.romm.StagingOutcome.Success) {
        val spec = outcome.launchSpec
        val session = sessionStore.current()
        val serverKey = session?.origin?.let { extractServerKey(it) } ?: "unknown-server"
        val userKey = session?.username ?: "unknown-user"
        val savePath = com.romm.androidtv.emulation.model.SavePathPolicy.autosaveSramPath(
            filesDir = filesDir,
            serverKey = serverKey,
            userKey = userKey,
            romId = spec.romId,
            romHash = spec.romHash,
        )

        lifecycleScope.launch {
            val requiredBios = when (spec.platformSlug) {
                "segacd" -> segaCdBiosManager.prepareForLaunch(filesDir.resolve("system")) to "Sega CD"
                "psx" -> psxBiosManager.prepareForLaunch(filesDir.resolve("system")) to "PlayStation"
                else -> null
            }
            if (requiredBios != null) {
                val (firmwareOutcome, biosSystemName) = requiredBios
                if (firmwareOutcome !is com.romm.androidtv.romm.FirmwareStagingOutcome.Success) {
                    withContext(Dispatchers.Main) {
                        preLaunchState = com.romm.androidtv.library.ui.SavePreLaunchState(
                            romId = spec.romId,
                            romHash = spec.romHash,
                        ).apply {
                            errorMessage = biosStagingError(firmwareOutcome, biosSystemName)
                        }
                    }
                    return@launch
                }
            }

            // Reuse trusted existing replica's expectedSramSizeBytes when available.
            val knownSramSize = session?.let { sess ->
                saveSyncCoordinator.findSaveReplicaByScope(
                    serverKey = extractServerKey(sess.origin),
                    userKey = sess.username ?: "",
                    romId = spec.romId,
                    romHash = spec.romHash,
                    slot = SavePathPolicy.AUTOSAVE_SLOT,
                )?.expectedSramSizeBytes
            }
            val preparation = saveLaunchOrchestrator.prepare(
                romId = spec.romId,
                romHash = spec.romHash,
                coreId = spec.coreId,
                coreBuildRevision = "", // Orchestrator re-resolves from CoreManifest.
                expectedSramSizeBytes = knownSramSize,
                fileName = spec.serverSaveFileName,
            )

            when (preparation) {
                is SaveLaunchOrchestrator.PreparationResult.AuthExpired -> {
                    // Pre-launch recovery: attempt exactly one foreground reconciliation.
                    val sess = sessionStore.current()
                    val origin = sess?.origin ?: currentOrigin
                    val username = sess?.username
                    Log.d(DIAG_TAG, "MainActivity.launchNative: authExpired sessionPresent=${sess != null}")

                    // No coherent session to reconcile — token is missing/undecryptable/unknown
                    // user, or the session was already cleared. Route to Credentials.
                    if (origin.isBlank() || username.isNullOrBlank()) {
                        routeToCredentials(username)
                        return@launch
                    }

                    // Ask the server about the stored client token ONCE to distinguish a
                    // definitively-invalid token from a transient network/TLS failure (spec
                    // 5.2.4-5.2.6). The token is checked first, as startup does: a device paired
                    // by code has no cookie session, so a cookie check alone always failed there
                    // and dropped a token the server still accepted. Only a token the server
                    // refuses, with no cookie session able to replace it, erases the session/token
                    // and routes to Credentials (5.2.7).
                    val recheck = authRepository.recheckClientToken(origin, username)
                    Log.d(DIAG_TAG, "MainActivity.launchNative: recheck=$recheck")
                    when (recheck) {
                        TokenRecheckResult.StillValid,
                        TokenRecheckResult.Replaced -> {
                            // The token is accepted, or a fresh one replaced it: retry preparation once.
                            val retryPreparation = saveLaunchOrchestrator.prepare(
                                romId = spec.romId,
                                romHash = spec.romHash,
                                coreId = spec.coreId,
                                coreBuildRevision = "",
                                expectedSramSizeBytes = knownSramSize,
                                fileName = spec.serverSaveFileName,
                            )
                            // Dispatch retry result (no recursive auth-expired recovery).
                            dispatchPreparationResult(retryPreparation, spec, savePath)
                        }
                        TokenRecheckResult.Refused -> {
                            // Definitive: the server refuses the token and nothing can replace it.
                            Log.d(DIAG_TAG, "MainActivity.launchNative: token refused — routing to Credentials")
                            authRepository.clearExpiredSession(origin, username)
                            routeToCredentials(username)
                        }
                        is TokenRecheckResult.Unverified -> {
                            // Transient network/TLS failure: preserve session + token, stay in Main.
                            Log.d(DIAG_TAG, "MainActivity.launchNative: transient verify failure — preserving session/token")
                            withContext(Dispatchers.Main) {
                                preLaunchState = com.romm.androidtv.library.ui.SavePreLaunchState(
                                    romId = spec.romId,
                                    romHash = spec.romHash,
                                ).apply { isAuthExpired = true }
                            }
                        }
                    }
                }

                else -> {
                    // All non-AuthExpired results (Ready, Conflict, Quarantined, Failed) are dispatched normally.
                    dispatchPreparationResult(preparation, spec, savePath)
                }
            }
        }
    }

    // ---- Pre-launch overlay rendering (conflict / quarantine / error) ----

    /**
     * Full-screen overlay covering everything while a game is being prepared and launched.
     *
     * 1. While [SavePreLaunchState.isStaging] is true ("Preparing…"), the overlay is
     *    transparent but consumes ALL input (clicks and D-pad/back key events) so the user
     *    cannot navigate away, back out, or re-trigger Play mid-preparation. Holding Back
     *    cancels the launch as long as [SavePreLaunchState.isCancellable].
     * 2. When [pendingNativeLaunch] is set, the overlay animates the screen to black over
     *    [LAUNCH_FADE_MS], then performs the emulation activity launch and clears the state.
     */
    @Composable
    private fun LaunchTransitionOverlay() {
        val isPreparing = preLaunchState?.isStaging == true
        val isCancellable = preLaunchState?.isCancellable == true
        val pending = pendingNativeLaunch
        val focusRequester = remember { FocusRequester() }
        val alpha = remember { Animatable(0f) }
        // Hoisted so the clickable never recreates an interaction source mid-composition.
        val interactionSource = remember { MutableInteractionSource() }

        var backHeld by remember { mutableStateOf(false) }
        LaunchedEffect(backHeld, isCancellable) {
            if (backHeld && isCancellable) {
                delay(HOLD_BACK_TO_CANCEL_LAUNCH_MS)
                backHeld = false
                cancelStaging()
            }
        }

        // A game that is already here starts right away, so the hint waits a moment.
        var showCancelHint by remember { mutableStateOf(false) }
        LaunchedEffect(isCancellable) {
            showCancelHint = false
            if (isCancellable) {
                delay(CANCEL_LAUNCH_HINT_DELAY_MS)
                showCancelHint = true
            }
        }

        // Keep the overlay transparent whenever there's no active fade-to-black. This composable
        // stays composed permanently (it's invoked unconditionally in setContent), so the Animatable
        // survives between games — without this reset, a stale alpha=1.0 from a previous launch would
        // make the overlay instantly black during the next game's "Preparing…" phase.
        LaunchedEffect(isPreparing, pending) {
            if (pending == null) {
                alpha.snapTo(0f)
            }
        }

        // Fade to black when we're ready to launch, then start EmulationActivity. The overlay
        // (and pendingNativeLaunch/preLaunchState) stays composed after launch so the black screen
        // covers the activity transition without the detail screen flashing; MainActivity.onStop
        // clears the state once EmulationActivity has fully taken over.
        LaunchedEffect(pending) {
            val target = pending != null
            if (target) {
                alpha.snapTo(0f)
                alpha.animateTo(1f, animationSpec = tween(LAUNCH_FADE_MS))
                val pendingLaunch = pending ?: return@LaunchedEffect
                if (!pendingLaunch.launched) {
                    pendingLaunch.launched = true
                    launchEmulationActivity(
                        pendingLaunch.spec,
                        pendingLaunch.savePath,
                        pendingLaunch.candidateMetadata,
                    )
                }
            }
        }

        // Request focus while the lock overlay is visible so all key events route to it.
        LaunchedEffect(isPreparing, pending != null) {
            if (isPreparing || pending != null) {
                focusRequester.requestFocus()
            }
        }

        if (isPreparing || pending != null) {
            Box(
                modifier = Modifier
                    .fillMaxSize()
                    .background(Color.Black.copy(alpha = alpha.value))
                    .focusRequester(focusRequester)
                    .focusable()
                    .clickable(
                        interactionSource = interactionSource,
                        indication = null,
                        onClick = {},
                    )
                    .onPreviewKeyEvent { event ->
                        // The B button counts as Back: taking it here keeps Android from turning it into one.
                        val keyCode = event.nativeKeyEvent.keyCode
                        if (keyCode == KeyEvent.KEYCODE_BACK || keyCode == KeyEvent.KEYCODE_BUTTON_B) {
                            when (event.nativeKeyEvent.action) {
                                KeyEvent.ACTION_DOWN -> if (event.nativeKeyEvent.repeatCount == 0) backHeld = true
                                KeyEvent.ACTION_UP -> backHeld = false
                            }
                        }
                        true
                    },
            ) {
                if (isCancellable && showCancelHint) {
                    val hasTouchscreen = com.romm.androidtv.platform.LocalDeviceProfile.current.hasTouchscreen
                    Text(
                        text = stringResource(
                            if (hasTouchscreen) R.string.launch_cancel else R.string.launch_hold_back_to_cancel,
                        ),
                        style = MaterialTheme.typography.titleMedium,
                        color = Color.White,
                        modifier = Modifier
                            .align(Alignment.BottomCenter)
                            .safeDrawingPadding()
                            .padding(bottom = 32.dp)
                            .background(Color.Black.copy(alpha = 0.8f), RoundedCornerShape(999.dp))
                            .then(if (hasTouchscreen) Modifier.clickable { cancelStaging() } else Modifier)
                            .padding(horizontal = 24.dp, vertical = 12.dp),
                    )
                }
            }
        }
    }

    @Composable
    private fun renderPreLaunchOverlay(state: com.romm.androidtv.library.ui.SavePreLaunchState) {
        val session = sessionStore.current()
        val username = session?.username ?: "unknown"

        if (state.conflictModel != null) {
            val actions = createConflictPresentationActions(state, username)
            com.romm.androidtv.library.ui.RommTvTheme {
                com.romm.androidtv.library.ui.SaveConflictScreen(
                    model = state.conflictModel!!,
                    actions = actions,
                )
            }
        } else if (state.quarantineModel != null) {
            val actions = object : com.romm.androidtv.library.ui.QuarantinePresentationAction {
                override fun dismiss() {
                    // Non-mutating: returns to game detail without filesystem/Room/network mutation.
                    state.clear()
                    preLaunchState = null
                    currentScreen = Screen.NATIVE_GAME_DETAIL
                }
            }
            com.romm.androidtv.library.ui.RommTvTheme {
                com.romm.androidtv.library.ui.SaveQuarantineScreen(
                    model = state.quarantineModel!!,
                    actions = actions,
                )
            }
        } else if (state.errorMessage != null) {
            // Safety fallback: error-only overlay (normally rendered inline in GameDetailScreen).
            com.romm.androidtv.library.ui.RommTvTheme {
                androidx.compose.foundation.layout.Column(
                    modifier = Modifier
                        .fillMaxSize()
                        .padding(32.dp),
                    horizontalAlignment = Alignment.CenterHorizontally,
                    verticalArrangement = androidx.compose.foundation.layout.Arrangement.Center,
                ) {
                    androidx.compose.material3.Text(
                        text = "Launch Blocked",
                        style = androidx.compose.material3.MaterialTheme.typography.headlineSmall,
                        color = com.romm.androidtv.library.ui.RommTvColors.TextPrimary,
                    )
                    androidx.compose.foundation.layout.Spacer(modifier = Modifier.height(8.dp))
                    androidx.compose.material3.Text(
                        text = state.errorMessage!!,
                        style = androidx.compose.material3.MaterialTheme.typography.bodyMedium,
                        color = Color(0xFFf44336),
                    )
                    androidx.compose.foundation.layout.Spacer(modifier = Modifier.height(24.dp))
                    androidx.compose.material3.TextButton(
                        onClick = {
                            state.clear()
                            preLaunchState = null
                            currentScreen = Screen.NATIVE_GAME_DETAIL
                        },
                        modifier = Modifier.tvButtonFocus(),
                    ) {
                        androidx.compose.material3.Text("Go Back", color = com.romm.androidtv.library.ui.RommTvColors.Romm300)
                    }
                }
            }
        }
    }

    /**
     * Creates a [ConflictPresentationAction] that delegates to the coordinator's
     * conflict resolution via its internal interface. Guards duplicate submissions
     * via [SavePreLaunchState.isResolving]. On success, proceeds to native launch.
     * On failure, stays on screen showing actionable error.
     */
    private fun createConflictPresentationActions(
        state: com.romm.androidtv.library.ui.SavePreLaunchState,
        username: String,
    ): com.romm.androidtv.library.ui.ConflictPresentationAction {
        return object : com.romm.androidtv.library.ui.ConflictPresentationAction {
            override fun keepLocal() {
                if (state.isResolving) return // Duplicate submission guard
                state.isResolving = true
                lifecycleScope.launch {
                    resolveConflictAndRelaunch(
                        state, ConflictChoice.KEEP_LOCAL, username,
                    )
                }
            }

            override fun keepServer() {
                if (state.isResolving) return // Duplicate submission guard
                state.isResolving = true
                lifecycleScope.launch {
                    resolveConflictAndRelaunch(
                        state, ConflictChoice.KEEP_SERVER, username,
                    )
                }
            }

            override fun cancel() {
                // Non-mutating: returns to game detail without filesystem/Room/network mutation and without launch.
                state.clear()
                preLaunchState = null
                currentScreen = Screen.NATIVE_GAME_DETAIL
            }
        }
    }

    /**
     * Shared conflict resolution + relaunch logic. Delegates to the coordinator's
     * internal [SaveSyncCoordinatorInternal.resolveConflict] which owns all DAO/store access.
     */
    private suspend fun resolveConflictAndRelaunch(
        state: com.romm.androidtv.library.ui.SavePreLaunchState,
        choice: ConflictChoice,
        username: String,
    ) {
        try {
            val session = sessionStore.current() ?: run {
                withContext(Dispatchers.Main) {
                    state.errorMessage = "No active session"
                    state.isResolving = false
                }
                return
            }

            val conflictModel = state.conflictModel ?: run {
                withContext(Dispatchers.Main) {
                    state.errorMessage = "No conflict model available for resolution."
                    state.isResolving = false
                }
                return
            }

            val result = (saveSyncCoordinator as com.romm.androidtv.romm.save.SaveSyncCoordinatorInternal).resolveConflict(
                ResolveConflictRequest(
                    sessionId = state.sessionId ?: 0,
                    serverOrigin = session.origin,
                    username = username,
                    romId = state.romId,
                    romHash = state.romHash,
                    slot = SavePathPolicy.AUTOSAVE_SLOT,
                    choice = choice,
                    operation = state.conflictOperation,
                    serverSaveId = conflictModel.server.saveId,
                    fileName = conflictModel.server.fileName,
                    serverSlot = conflictModel.server.slot,
                    serverEmulator = conflictModel.server.coreId,
                    reason = conflictModel.description.ifBlank { "both changed since last sync" },
                )
            )

            if (result is com.romm.androidtv.romm.save.ConflictResolutionResult.Success) {
                val relaunchState = com.romm.androidtv.library.ui.SavePreLaunchState(
                    romId = state.romId,
                    romHash = state.romHash,
                ).apply { isStaging = true }
                withContext(Dispatchers.Main) {
                    state.clear()
                    preLaunchState = relaunchState
                    currentScreen = Screen.NATIVE_GAME_DETAIL
                }
                lifecycleScope.launch {
                    val relaunchOutcome = romRepository.stageForLaunch(state.romId)
                    if (relaunchOutcome is com.romm.androidtv.romm.StagingOutcome.Success) {
                        launchStagedRomNativeLibrary(relaunchOutcome)
                    } else {
                        withContext(Dispatchers.Main) {
                            relaunchState.isStaging = false
                            relaunchState.errorMessage =
                                "Relaunch failed: ${StagingOutcomeMessage.toUserMessage(relaunchOutcome)}"
                        }
                    }
                }
            } else if (result is com.romm.androidtv.romm.save.ConflictResolutionResult.Failure) {
                withContext(Dispatchers.Main) {
                    state.errorMessage = "Resolution failed: ${result.reason}"
                    state.isResolving = false
                }
            }
        } catch (e: Exception) {
            withContext(Dispatchers.Main) {
                state.errorMessage = "Resolution error: ${e.message ?: "unknown"}"
                state.isResolving = false
            }
        }
    }

    // ---- Event dispatch: controller routing at Activity boundary ----

    /**
     * Policy:
     * - Android Back is ALWAYS reserved for native overlay (never consumed by WebView).
     * - All screens are native Compose UI, so D-pad/buttons always go directly to native
     *   UI here; the controller router is only consulted for capture (controller
     *   configuration) and physical-activity bookkeeping, never to consume events.
     */
    @Suppress("RestrictedApi")
    override fun dispatchKeyEvent(event: KeyEvent): Boolean {
        // Android Back is always reserved for native handling
        if (event.keyCode == KeyEvent.KEYCODE_BACK) {
            return super.dispatchKeyEvent(event)
        }
        if (event.action == KeyEvent.ACTION_DOWN && event.repeatCount == 0) {
            controllerRouter.recordPhysicalInputActivity(event.deviceId)
        }

        // Phase 4: capture raw input before all normal routing. Returns non-null
        // (consume) only while a capture is active; null when Idle lets the
        // existing per-screen routing below run completely unchanged.
        captureCoordinator.onKeyEvent(event)?.let { return it }

        return super.dispatchKeyEvent(event)
    }

    override fun dispatchGenericMotionEvent(event: MotionEvent): Boolean {
        // Phase 4: capture raw input before all normal routing (see dispatchKeyEvent).
        captureCoordinator.onMotionEvent(event)?.let { return it }

        return super.dispatchGenericMotionEvent(event)
    }

    override fun onDestroy() {
        // Phase 4: capture must not survive activity destroy (spec rule 8).
        captureCoordinator.cancel()
        val inputManager = getSystemService(INPUT_SERVICE) as InputManager
        try {
            inputManager.unregisterInputDeviceListener(controllerRouter)
            inputManager.unregisterInputDeviceListener(captureCoordinator)
        } catch (_: Exception) {
            // Already unregistered or activity finishing
        }
        super.onDestroy()
    }
}

internal fun shouldFinishDuplicateLauncherActivity(
    isTaskRoot: Boolean,
    action: String?,
    categories: Set<String>?,
): Boolean {
    if (isTaskRoot || action != Intent.ACTION_MAIN) return false
    return categories?.contains(Intent.CATEGORY_LAUNCHER) == true ||
        categories?.contains(Intent.CATEGORY_LEANBACK_LAUNCHER) == true
}
