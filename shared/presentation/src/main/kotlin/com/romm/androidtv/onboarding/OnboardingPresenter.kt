package com.romm.androidtv.onboarding

import com.romm.androidtv.auth.LoginCompletionResult
import com.romm.androidtv.auth.QrLoginPollResult
import com.romm.androidtv.auth.QrLoginSession
import com.romm.androidtv.auth.QrLoginStartResult
import com.romm.androidtv.auth.ServerValidationResult
import com.romm.androidtv.network.InvalidReason
import com.romm.androidtv.network.RommServerAddress
import com.romm.androidtv.network.ServerAddressResult
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.TimeoutCancellationException
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.MutableSharedFlow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.SharedFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asSharedFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch
import kotlinx.coroutines.withTimeout

/**
 * Backstop timeout for server validation: a hung network call must not leave
 * [OnboardingUiState.serverAction] stuck in Loading forever (fault containment).
 */
private const val VALIDATION_TIMEOUT_MILLIS = 20_000L

/**
 * Number of consecutive transient poll network failures tolerated before surfacing
 * [QrLoginError.NETWORK]. Prevents brief Wi-Fi hiccups or OS background-transition
 * socket resets from terminating an otherwise live pairing code.
 */
private const val MAX_CONSECUTIVE_QR_POLL_NETWORK_FAILURES = 3

/**
 * Narrow functional dependencies injected into [OnboardingPresenter] (spec
 * section 10). Kept as `fun interface`s so the presenter never touches OkHttp,
 * repositories, or platform framework objects, and so tests can substitute
 * controllable fakes with zero mocking infrastructure.
 */
fun interface ValidateRommServer {
    suspend operator fun invoke(origin: String): ServerValidationResult
}

fun interface PersistValidatedOrigin {
    suspend operator fun invoke(origin: String): Boolean
}

fun interface LoginToRomm {
    suspend operator fun invoke(origin: String, username: String, password: CharArray): LoginCompletionResult
}

/**
 * Establishes a durable anonymous read-only (kiosk/demo) session for [origin],
 * bypassing username/password login entirely. Returns whether the session persisted.
 */
fun interface EstablishKioskSession {
    suspend operator fun invoke(origin: String): Boolean
}

/**
 * User-confirmed remediation for [LoginCompletionResult.TokenLimitReached]: removes the
 * account's single oldest client token to free a slot. Returns whether that succeeded.
 */
fun interface RemoveOldestClientToken {
    suspend operator fun invoke(origin: String): Boolean
}

fun interface BeginQrLogin {
    suspend operator fun invoke(origin: String): QrLoginStartResult
}

fun interface PollQrLogin {
    suspend operator fun invoke(origin: String, session: QrLoginSession): QrLoginPollResult
}

/**
 * Phase 3 onboarding state machine (spec sections 4.3, 4.4, 6).
 *
 * Owns the three-step WELCOME → SERVER → CREDENTIALS flow. All async work runs
 * in [scope]. Every network boundary is abstracted behind the fun interfaces
 * above, and every low-level failure is mapped to a user-facing String here —
 * nothing network-specific ever reaches [OnboardingUiState].
 *
 * Concurrency rules:
 *  - single-flight: a second validate/login while Loading is a no-op;
 *  - editing cancels/invalidates any in-flight action via a generation counter,
 *    so late responses never advance the flow;
 *  - only the in-flight action is disabled.
 *
 * Completion is a one-shot [OnboardingEffect.Completed] emitted exactly once via
 * a buffered [SharedFlow] (not transient state).
 */
class OnboardingPresenter(
    private val scope: CoroutineScope,
    private val validateRommServer: ValidateRommServer,
    private val persistValidatedOrigin: PersistValidatedOrigin,
    private val loginToRomm: LoginToRomm,
    private val removeOldestClientToken: RemoveOldestClientToken,
    private val establishKioskSession: EstablishKioskSession,
    private val beginQrLogin: BeginQrLogin,
    private val pollQrLogin: PollQrLogin,
    initialServerInput: String,
    private val initialStep: OnboardingStep = OnboardingStep.WELCOME,
    private val initialUsername: String = "",
) {

    private val initialNormalizedOrigin = if (initialStep == OnboardingStep.CREDENTIALS) {
        (RommServerAddress.parseAndNormalize(initialServerInput) as? ServerAddressResult.Valid)?.origin
    } else {
        null
    }

    private val _uiState = MutableStateFlow(
        OnboardingUiState(
            step = initialStep,
            serverInput = initialServerInput,
            normalizedOrigin = initialNormalizedOrigin,
            username = initialUsername,
        ),
    )
    val uiState: StateFlow<OnboardingUiState> = _uiState.asStateFlow()

    private val _effects = MutableSharedFlow<OnboardingEffect>(extraBufferCapacity = 1)
    val effects: SharedFlow<OnboardingEffect> = _effects.asSharedFlow()

    /** Incremented on every server edit to invalidate in-flight validation. */
    private var serverValidationGeneration = 0

    /** Incremented on every credential edit to invalidate in-flight login. */
    private var loginGeneration = 0

    /** Guards one-shot completion emission. */
    private var completedEmitted = false
    private var qrLoginJob: Job? = null
    private var activeQrSession: Pair<String, QrLoginSession>? = null
    private var qrPollingPaused = false

    init {
        initialNormalizedOrigin?.let { origin ->
            startQrLogin(origin)
            // When entering CREDENTIALS directly (e.g. from Settings → Sign in with QR / OIDC),
            // refresh heartbeat capabilities in the background so OIDC-only servers hide the
            // username/password form and show the configured OIDC provider label.
            scope.launch {
                val result = runCatching {
                    withTimeout(VALIDATION_TIMEOUT_MILLIS) { validateRommServer(origin) }
                }.getOrNull()
                if (result is ServerValidationResult.Valid && !result.kioskMode) {
                    _uiState.update { current ->
                        if (current.step == OnboardingStep.CREDENTIALS && current.normalizedOrigin == origin) {
                            current.copy(
                                userpassEnabled = result.heartbeat.userpassEnabled,
                                oidcEnabled = result.heartbeat.oidcEnabled,
                                oidcProvider = result.heartbeat.oidcProvider,
                            )
                        } else {
                            current
                        }
                    }
                }
            }
        }
    }

    // ------------------------------------------------------------------ Events

    fun onContinue() {
        val state = _uiState.value
        if (state.step != OnboardingStep.WELCOME) return
        _uiState.update { it.copy(step = OnboardingStep.SERVER) }
    }

    fun onServerChanged(value: String) {
        serverValidationGeneration++
        _uiState.update {
            it.copy(
                serverInput = value,
                serverError = null,
                normalizedOrigin = null,
                serverAction = AsyncActionState.Idle,
            )
        }
    }

    fun onValidateServer() {
        val state = _uiState.value
        if (state.step != OnboardingStep.SERVER) return
        if (state.serverAction == AsyncActionState.Loading) return // single-flight

        val trimmed = state.serverInput.trim()
        when (val parsed = RommServerAddress.parseAndNormalize(trimmed)) {
            is ServerAddressResult.Invalid -> {
                // Local rejection — NO network call.
                val error = if (parsed.reason == InvalidReason.INSECURE_PUBLIC_HTTP) {
                    OnboardingServerError.InsecurePublicHttp
                } else {
                    OnboardingServerError.InvalidAddress
                }
                _uiState.update {
                    it.copy(serverError = error, serverAction = AsyncActionState.Idle)
                }
            }

            is ServerAddressResult.Valid -> {
                val origin = parsed.origin
                val generation = serverValidationGeneration
                _uiState.update {
                    it.copy(serverAction = AsyncActionState.Loading, serverError = null)
                }
                scope.launch {
                    try {
                        // Backstop: a hung validation must not spin the UI forever.
                        val result = withTimeout(VALIDATION_TIMEOUT_MILLIS) { validateRommServer(origin) }
                        handleServerValidationResult(generation, result)
                    } catch (error: TimeoutCancellationException) {
                        // Hung network call — mapped like NetworkFailure (see handleServerValidationResult).
                        if (generation == serverValidationGeneration) {
                            setServerError(OnboardingServerError.InvalidAddress)
                        }
                    } catch (error: CancellationException) {
                        throw error // scope teardown — never mask cancellation
                    } catch (error: Exception) {
                        // Fault containment: a storage/IO hiccup must surface as an error and
                        // release the spinner, never leave serverAction stuck in Loading.
                        if (generation == serverValidationGeneration) {
                            setServerError(OnboardingServerError.InvalidAddress)
                        }
                    } finally {
                        _uiState.update { it.copy(serverAction = AsyncActionState.Idle) }
                    }
                }
            }
        }
    }

    fun onUsernameChanged(value: String) {
        loginGeneration++
        _uiState.update {
            it.copy(username = value, loginError = null, loginAction = AsyncActionState.Idle)
        }
    }

    fun onPasswordChanged(value: String) {
        loginGeneration++
        _uiState.update {
            it.copy(password = value, loginError = null, loginAction = AsyncActionState.Idle)
        }
    }

    fun onLogin() {
        val state = _uiState.value
        if (state.step != OnboardingStep.CREDENTIALS) return
        if (state.loginAction == AsyncActionState.Loading) return // single-flight

        val origin = state.normalizedOrigin
        val trimmedUsername = state.username.trim()
        if (origin == null || trimmedUsername.isBlank() || state.password.isBlank()) {
            // Local rejection — NO network call.
            _uiState.update {
                it.copy(loginError = OnboardingLoginError.RequiredFields, loginAction = AsyncActionState.Idle)
            }
            return
        }

        val generation = loginGeneration
        val activeQrLogin = qrLoginJob
        activeQrLogin?.cancel()
        qrLoginJob = null
        activeQrSession = null
        _uiState.update { it.copy(qrLoginState = QrLoginUiState.Idle) }
        _uiState.update { it.copy(loginAction = AsyncActionState.Loading, loginError = null) }

        scope.launch {
            activeQrLogin?.join()
            val passwordChars = state.password.toCharArray()
            val result = loginToRomm(origin, trimmedUsername, passwordChars)
            handleLoginResult(generation, result)
        }
    }

    /**
     * User-confirmed action offered alongside [OnboardingLoginError.TokenLimitReached]:
     * removes the account's oldest client token to free a slot, then retries the exact same
     * login the user just attempted (username/password are still held in state — they are
     * only cleared on success or on navigating back). Never invoked automatically; the user
     * must explicitly tap this, since revoking a token can sign out another device.
     */
    fun onRemoveOldestDeviceAndRetry() {
        val state = _uiState.value
        if (state.step != OnboardingStep.CREDENTIALS) return
        if (state.loginError !is OnboardingLoginError.TokenLimitReached) return
        if (state.loginAction == AsyncActionState.Loading) return // single-flight

        val origin = state.normalizedOrigin
        val trimmedUsername = state.username.trim()
        if (origin == null || trimmedUsername.isBlank() || state.password.isBlank()) {
            _uiState.update {
                it.copy(loginError = OnboardingLoginError.RequiredFields, loginAction = AsyncActionState.Idle)
            }
            return
        }

        val generation = loginGeneration
        val activeQrLogin = qrLoginJob
        activeQrLogin?.cancel()
        qrLoginJob = null
        activeQrSession = null
        _uiState.update { it.copy(loginAction = AsyncActionState.Loading, loginError = null) }
        _uiState.update { it.copy(qrLoginState = QrLoginUiState.Idle) }

        scope.launch {
            activeQrLogin?.join()
            val removed = removeOldestClientToken(origin)
            if (generation != loginGeneration) return@launch // edited meanwhile — ignore

            if (!removed) {
                // Couldn't free a slot automatically — restore the same error so the user can
                // retry the removal, or back out and manage devices manually on the server.
                _uiState.update {
                    it.copy(loginError = OnboardingLoginError.TokenLimitReached, loginAction = AsyncActionState.Idle)
                }
                startQrLogin(origin)
                return@launch
            }

            val passwordChars = state.password.toCharArray()
            val result = loginToRomm(origin, trimmedUsername, passwordChars)
            handleLoginResult(generation, result)
        }
    }

    fun onBack() {
        val state = _uiState.value
        when (state.step) {
            OnboardingStep.CREDENTIALS -> {
                loginGeneration++
                qrLoginJob?.cancel()
                qrLoginJob = null
                activeQrSession = null
                _uiState.update {
                    it.copy(
                        step = OnboardingStep.SERVER,
                        password = "",
                        loginError = null,
                        loginAction = AsyncActionState.Idle,
                        qrLoginState = QrLoginUiState.Idle,
                    )
                }
            }

            OnboardingStep.SERVER -> {
                serverValidationGeneration++
                _uiState.update {
                    it.copy(
                        step = OnboardingStep.WELCOME,
                        serverError = null,
                        serverAction = AsyncActionState.Idle,
                        normalizedOrigin = null,
                    )
                }
            }

            OnboardingStep.WELCOME -> {
                // No-op: the host screen finishes itself (Phase 5).
            }
        }
    }

    fun onRetryQrLogin() {
        val origin = _uiState.value.normalizedOrigin ?: return
        activeQrSession = null
        startQrLogin(origin)
    }

    /**
     * Pauses background QR polling while the host is backgrounded (e.g. when the user taps
     * "Open in Browser" on the same device and Android restricts background network access).
     * Preserves the active [QrLoginSession] so returning to the app immediately resumes polling
     * the same pairing code instead of failing with a background network error.
     */
    fun onQrPollingPaused() {
        qrPollingPaused = true
        qrLoginJob?.cancel()
        qrLoginJob = null
    }

    /**
     * Resumes QR polling when the host returns to the foreground. If a pairing session is still
     * live, immediately polls that same session so a same-device browser approval completes
     * without waiting or requesting a new code.
     */
    fun onQrPollingResumed() {
        qrPollingPaused = false
        val state = _uiState.value
        if (state.step != OnboardingStep.CREDENTIALS) return
        if (state.loginAction == AsyncActionState.Loading) return
        if (qrLoginJob?.isActive == true) return

        val existing = activeQrSession
        if (existing != null && existing.first == state.normalizedOrigin) {
            qrLoginJob = scope.launch { pollQrSession(existing.first, existing.second) }
            return
        }

        val origin = state.normalizedOrigin ?: return
        if (state.qrLoginState == QrLoginUiState.Idle || state.qrLoginState == QrLoginUiState.Loading) {
            startQrLogin(origin)
        }
    }

    // ------------------------------------------------------------- Async mapping

    private suspend fun handleServerValidationResult(
        generation: Int,
        result: ServerValidationResult,
    ) {
        if (generation != serverValidationGeneration) return // stale — ignore
        when (result) {
            is ServerValidationResult.Valid ->
                if (result.kioskMode) {
                    handleKioskValid(result.origin, generation)
                } else {
                    handleAuthenticatedValid(
                        origin = result.origin,
                        generation = generation,
                        userpassEnabled = result.heartbeat.userpassEnabled,
                        oidcEnabled = result.heartbeat.oidcEnabled,
                        oidcProvider = result.heartbeat.oidcProvider,
                    )
                }

            ServerValidationResult.InvalidAddress ->
                setServerError(OnboardingServerError.InvalidAddress)

            ServerValidationResult.NotRomm ->
                setServerError(OnboardingServerError.NotRomm)

            ServerValidationResult.NetworkFailure ->
                setServerError(OnboardingServerError.InvalidAddress)

            ServerValidationResult.TlsFailure ->
                setServerError(OnboardingServerError.InvalidAddress)

            ServerValidationResult.SetupIncomplete ->
                setServerError(OnboardingServerError.SetupIncomplete)

            ServerValidationResult.UserpassDisabled ->
                setServerError(OnboardingServerError.UserpassDisabled)

            ServerValidationResult.InsecurePublicHttp ->
                setServerError(OnboardingServerError.InsecurePublicHttp)
        }
    }

    /**
     * Kiosk (anonymous read-only demo) server: no username/password login exists, so
     * persist the origin, establish the anonymous session, and complete onboarding —
     * skipping the CREDENTIALS step entirely.
     */
    private suspend fun handleKioskValid(origin: String, generation: Int) {
        try {
            val persistedOrigin = persistValidatedOrigin(origin)
            if (generation != serverValidationGeneration) return // edited meanwhile
            if (!persistedOrigin) {
                setServerError(OnboardingServerError.PersistenceFailure)
                return
            }
            val established = establishKioskSession(origin)
            if (generation != serverValidationGeneration) return // edited meanwhile
            if (!established) {
                setServerError(OnboardingServerError.PersistenceFailure)
                return
            }
            if (completedEmitted) return
            completedEmitted = true
            _effects.emit(OnboardingEffect.Completed)
            _uiState.update {
                it.copy(
                    normalizedOrigin = origin,
                    serverError = null,
                    serverAction = AsyncActionState.Idle,
                )
            }
        } finally {
            // Every exit path — including the stale-generation early returns and the one-shot
            // completed guard — must release the spinner; never leave it stuck in Loading.
            _uiState.update { it.copy(serverAction = AsyncActionState.Idle) }
        }
    }

    private suspend fun handleAuthenticatedValid(
        origin: String,
        generation: Int,
        userpassEnabled: Boolean = true,
        oidcEnabled: Boolean = false,
        oidcProvider: String? = null,
    ) {
        val persisted = persistValidatedOrigin(origin)
        if (generation != serverValidationGeneration) return // edited meanwhile
        if (!persisted) {
            _uiState.update {
                it.copy(
                    serverError = OnboardingServerError.PersistenceFailure,
                    serverAction = AsyncActionState.Idle,
                )
            }
        } else {
            _uiState.update {
                it.copy(
                    normalizedOrigin = origin,
                    step = OnboardingStep.CREDENTIALS,
                    userpassEnabled = userpassEnabled,
                    oidcEnabled = oidcEnabled,
                    oidcProvider = oidcProvider,
                    serverError = null,
                    serverAction = AsyncActionState.Idle,
                )
            }
            startQrLogin(origin)
        }
    }

    private fun setServerError(error: OnboardingServerError) {
        _uiState.update {
            it.copy(serverError = error, serverAction = AsyncActionState.Idle)
        }
    }

    private suspend fun handleLoginResult(
        generation: Int,
        result: LoginCompletionResult,
    ) {
        if (generation != loginGeneration) return // stale — ignore
        when (result) {
            is LoginCompletionResult.Success -> {
                if (!completedEmitted) {
                    completedEmitted = true
                    _effects.emit(OnboardingEffect.Completed)
                }
                _uiState.update {
                    it.copy(
                        password = "",
                        loginError = null,
                        loginAction = AsyncActionState.Idle,
                    )
                }
            }

            LoginCompletionResult.InvalidCredentials ->
                setLoginErrorAndRestartQr(OnboardingLoginError.InvalidCredentials)

            LoginCompletionResult.NetworkFailure ->
                setLoginErrorAndRestartQr(OnboardingLoginError.NetworkFailure)

            LoginCompletionResult.TlsFailure ->
                setLoginErrorAndRestartQr(OnboardingLoginError.TlsFailure)

            LoginCompletionResult.ServerFailure ->
                setLoginErrorAndRestartQr(OnboardingLoginError.ServerFailure)

            LoginCompletionResult.VerificationFailure ->
                setLoginErrorAndRestartQr(OnboardingLoginError.VerificationFailure)

            LoginCompletionResult.TokenCreationFailure,
            LoginCompletionResult.TokenVerificationFailure,
            LoginCompletionResult.PersistenceFailure ->
                setLoginErrorAndRestartQr(OnboardingLoginError.DeviceCredentialFailure)

            LoginCompletionResult.TokenLimitReached ->
                setLoginErrorAndRestartQr(OnboardingLoginError.TokenLimitReached)
        }
    }

    private fun setLoginErrorAndRestartQr(error: OnboardingLoginError) {
        setLoginError(error)
        _uiState.value.normalizedOrigin?.let(::startQrLogin)
    }

    private fun startQrLogin(origin: String) {
        qrLoginJob?.cancel()
        qrLoginJob = null
        activeQrSession = null
        _uiState.update { it.copy(qrLoginState = QrLoginUiState.Loading) }
        if (qrPollingPaused) return
        qrLoginJob = scope.launch {
            when (val start = beginQrLogin(origin)) {
                QrLoginStartResult.Unsupported ->
                    _uiState.update { it.copy(qrLoginState = QrLoginUiState.Unsupported) }
                QrLoginStartResult.NetworkFailure ->
                    _uiState.update {
                        it.copy(qrLoginState = QrLoginUiState.Error(QrLoginError.NETWORK))
                    }
                QrLoginStartResult.PersistenceFailure ->
                    _uiState.update {
                        it.copy(qrLoginState = QrLoginUiState.Error(QrLoginError.DEVICE_IDENTITY_PERSISTENCE))
                    }
                is QrLoginStartResult.Ready -> {
                    activeQrSession = origin to start.session
                    pollQrSession(origin, start.session)
                }
            }
        }
    }

    private suspend fun pollQrSession(origin: String, session: QrLoginSession) {
        _uiState.update { it.copy(qrLoginState = QrLoginUiState.Ready(session)) }
        var intervalSeconds = session.pollIntervalSeconds
        var consecutiveNetworkFailures = 0
        while (true) {
            when (val result = pollQrLogin(origin, session)) {
                QrLoginPollResult.Pending -> {
                    consecutiveNetworkFailures = 0
                    delay(intervalSeconds * 1_000L)
                }
                QrLoginPollResult.SlowDown -> {
                    consecutiveNetworkFailures = 0
                    intervalSeconds += 5
                    delay(intervalSeconds * 1_000L)
                }
                QrLoginPollResult.Denied -> {
                    activeQrSession = null
                    _uiState.update { it.copy(qrLoginState = QrLoginUiState.Denied) }
                    return
                }
                QrLoginPollResult.Expired -> {
                    activeQrSession = null
                    _uiState.update { it.copy(qrLoginState = QrLoginUiState.Expired) }
                    return
                }
                QrLoginPollResult.NetworkFailure -> {
                    consecutiveNetworkFailures++
                    if (consecutiveNetworkFailures < MAX_CONSECUTIVE_QR_POLL_NETWORK_FAILURES) {
                        delay(intervalSeconds * 1_000L)
                    } else {
                        _uiState.update {
                            it.copy(qrLoginState = QrLoginUiState.Error(QrLoginError.NETWORK))
                        }
                        return
                    }
                }
                QrLoginPollResult.InsufficientScopes -> {
                    activeQrSession = null
                    _uiState.update {
                        it.copy(qrLoginState = QrLoginUiState.Error(QrLoginError.INSUFFICIENT_SCOPES))
                    }
                    return
                }
                QrLoginPollResult.VerificationFailure -> {
                    activeQrSession = null
                    _uiState.update {
                        it.copy(qrLoginState = QrLoginUiState.Error(QrLoginError.VERIFICATION))
                    }
                    return
                }
                QrLoginPollResult.TokenPersistenceFailure -> {
                    activeQrSession = null
                    _uiState.update {
                        it.copy(qrLoginState = QrLoginUiState.Error(QrLoginError.TOKEN_PERSISTENCE))
                    }
                    return
                }
                QrLoginPollResult.TokenVerificationFailure -> {
                    activeQrSession = null
                    _uiState.update {
                        it.copy(qrLoginState = QrLoginUiState.Error(QrLoginError.TOKEN_VERIFICATION))
                    }
                    return
                }
                QrLoginPollResult.DeviceIdentityPersistenceFailure -> {
                    activeQrSession = null
                    _uiState.update {
                        it.copy(qrLoginState = QrLoginUiState.Error(QrLoginError.DEVICE_IDENTITY_PERSISTENCE))
                    }
                    return
                }
                QrLoginPollResult.SessionPersistenceFailure -> {
                    activeQrSession = null
                    _uiState.update {
                        it.copy(qrLoginState = QrLoginUiState.Error(QrLoginError.SESSION_PERSISTENCE))
                    }
                    return
                }
                is QrLoginPollResult.Success -> {
                    activeQrSession = null
                    if (!completedEmitted) {
                        completedEmitted = true
                        _effects.emit(OnboardingEffect.Completed)
                    }
                    _uiState.update {
                        it.copy(
                            username = result.verifiedUser.username.orEmpty(),
                            password = "",
                            loginError = null,
                            loginAction = AsyncActionState.Idle,
                        )
                    }
                    return
                }
            }
        }
    }

    /** On credential failure: keep username + masked password, return to Idle. */
    private fun setLoginError(error: OnboardingLoginError) {
        _uiState.update {
            it.copy(loginError = error, loginAction = AsyncActionState.Idle)
        }
    }

    /**
     * Teardown hook invoked by the host (e.g. a lifecycle wrapper's onCleared):
     * the password String lives only in state; clear it on teardown so it is
     * eligible for GC immediately. The CharArray handed to LoginToRomm is
     * zeroed by the repository (existing behavior).
     */
    fun onCleared() {
        _uiState.update { it.copy(password = "") }
    }

}
