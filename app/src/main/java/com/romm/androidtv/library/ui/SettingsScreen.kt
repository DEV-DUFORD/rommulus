package com.romm.androidtv.library.ui

import com.romm.androidtv.R
import androidx.compose.ui.res.stringResource
import com.romm.androidtv.library.RommTheme
import android.content.ActivityNotFoundException
import android.content.Intent
import android.net.Uri
import androidx.activity.compose.BackHandler
import androidx.compose.foundation.background
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.RowScope
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.filled.CheckCircle
import androidx.compose.material.icons.filled.Error
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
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
import androidx.compose.ui.focus.FocusDirection
import androidx.compose.ui.focus.FocusRequester
import androidx.compose.ui.focus.focusProperties
import androidx.compose.ui.focus.focusRequester
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.layout.onGloballyPositioned
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalFocusManager
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import androidx.lifecycle.viewmodel.compose.viewModel
import com.romm.androidtv.library.ConnectionCheckState
import com.romm.androidtv.library.SettingsLoginState
import com.romm.androidtv.library.SettingsViewModel
import com.romm.androidtv.library.ui.TvSwitch
import com.romm.androidtv.platform.currentDeviceProfile

/**
 * Native Settings screen for the LibraryScaffold sidebar (SETTINGS destination).
 *
 * Features:
 * - Editable RomM server origin with real-time validation
 * - Save, Restore Default, Check Connection actions
 * - Inline success/error feedback
 * - Read-only session info (username) and app version
 * - D-pad navigable via focusRequester chain + semantic onClick
 */
@Composable
@OptIn(ExperimentalLayoutApi::class)
fun SettingsScreen(
    modifier: Modifier = Modifier,
    viewModelFactory: SettingsViewModel.Factory,
    onOpenSegaCdBios: () -> Unit = {},
    onOpenPlayStationBios: () -> Unit = {},
    onOpenControllerSettings: () -> Unit = {},
    onOpenOnScreenControllerSettings: () -> Unit = {},
    onSignInWithQrOrOidc: () -> Unit = {},
) {
    val viewModel: SettingsViewModel = viewModel(factory = viewModelFactory)

    val uiState by viewModel.uiState.collectAsState()

    val focusManager = LocalFocusManager.current
    val originFieldFocusRequester = remember { FocusRequester() }
    val checkConnectionFocusRequester = remember { FocusRequester() }
    val saveFocusRequester = remember { FocusRequester() }
    val restoreDefaultFocusRequester = remember { FocusRequester() }
    val usernameFieldFocusRequester = remember { FocusRequester() }
    val passwordFieldFocusRequester = remember { FocusRequester() }
    val loginFocusRequester = remember { FocusRequester() }
    val logoutFocusRequester = remember { FocusRequester() }
    val filterToggleFocusRequester = remember { FocusRequester() }
    val streamableToggleFocusRequester = remember { FocusRequester() }
    val controllerSettingsFocusRequester = remember { FocusRequester() }
    val onScreenControllerSettingsFocusRequester = remember { FocusRequester() }
    val segaCdFocusRequester = remember { FocusRequester() }
    val playStationFocusRequester = remember { FocusRequester() }
    val verifySha1FocusRequester = remember { FocusRequester() }
    val autocleanFocusRequester = remember { FocusRequester() }
    val onScreenControlsFocusRequester = remember { FocusRequester() }
    val touchControlHapticsFocusRequester = remember { FocusRequester() }
    val themeFocusRequester = remember { FocusRequester() }
    val licensesFocusRequester = remember { FocusRequester() }
    val privacyFocusRequester = remember { FocusRequester() }
    var showThemeDialog by remember { mutableStateOf(false) }
    var showLicensesDialog by remember { mutableStateOf(false) }
    var privacyOpenError by remember { mutableStateOf(false) }

    val context = LocalContext.current
    val profile = currentDeviceProfile()

    LaunchedEffect(Unit) {
        viewModel.refresh()
        focusManager.clearFocus()
        runCatching { originFieldFocusRequester.requestFocus() }
    }

    Column(
        modifier = modifier
            .fillMaxSize()
            .background(RommTvColors.NightHi)
            .verticalScroll(rememberScrollState())
            .padding(if (profile.usePortraitTouchLayout) 16.dp else 32.dp),
    ) {
        // ---- Title ----
        Text(
            text = stringResource(R.string.ui_settings),
            style = MaterialTheme.typography.headlineMedium,
            color = RommTvColors.TextPrimary,
            modifier = Modifier.padding(bottom = 24.dp),
        )

        // ---- Server section ----
        Text(
            text = stringResource(R.string.ui_server),
            style = MaterialTheme.typography.titleLarge,
            color = RommTvColors.Romm300,
            modifier = Modifier.padding(bottom = 8.dp),
        )

        ControllerFriendlyTextField(
            value = uiState.originText,
            onValueChange = viewModel::onOriginTextChanged,
            label = { Text(stringResource(R.string.ui_server_address), color = RommTvColors.TextSecondary) },
            placeholder = { Text("https://romm.example.com", color = RommTvColors.TextSecondary) },
            isError = uiState.validationError != null,
            singleLine = true,
            keyboardOptions = KeyboardOptions(imeAction = ImeAction.Done),
            keyboardActions = KeyboardActions(
                onDone = { focusManager.moveFocus(FocusDirection.Down) },
            ),
            modifier = Modifier
                .fillMaxWidth()
                .focusRequester(originFieldFocusRequester),
            colors = androidx.compose.material3.TextFieldDefaults.colors(
                focusedContainerColor = RommTvColors.NightLo,
                unfocusedContainerColor = RommTvColors.NightLo,
                focusedIndicatorColor = if (uiState.validationError != null)
                    Color(0xFFf44336) else RommTvColors.Romm500,
                unfocusedIndicatorColor = RommTvColors.TextSecondary.copy(alpha = 0.3f),
            ),
            touchEditEnabled = profile.hasTouchscreen,
        )

        // Validation error
        uiState.validationError?.let { error ->
            Row(
                modifier = Modifier.padding(top = 4.dp, start = 16.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                Icon(
                    imageVector = Icons.Filled.Error,
                    contentDescription = null,
                    tint = Color(0xFFf44336),
                    modifier = Modifier.padding(end = 4.dp),
                )
                Text(text = localizedMessage(error), color = Color(0xFFf44336), style = MaterialTheme.typography.bodySmall)
            }
        }

        Spacer(modifier = Modifier.height(12.dp))

        if (profile.usePortraitTouchLayout) {
            FlowRow(
                horizontalArrangement = Arrangement.spacedBy(12.dp),
                verticalArrangement = Arrangement.spacedBy(8.dp),
                modifier = Modifier.fillMaxWidth(),
            ) {
                SettingsServerActionButtons(
                    checkConnectionFocusRequester = checkConnectionFocusRequester,
                    saveFocusRequester = saveFocusRequester,
                    restoreDefaultFocusRequester = restoreDefaultFocusRequester,
                    isCheckingConnection = uiState.connectionCheck is ConnectionCheckState.Loading,
                    onCheckConnection = viewModel::onCheckConnection,
                    onSave = viewModel::onSave,
                    onRestoreDefault = viewModel::onRestoreDefault,
                )
            }
        } else {
            Row(
                horizontalArrangement = Arrangement.spacedBy(12.dp),
                modifier = Modifier.fillMaxWidth(),
            ) {
                SettingsServerActionButtons(
                    checkConnectionFocusRequester = checkConnectionFocusRequester,
                    saveFocusRequester = saveFocusRequester,
                    restoreDefaultFocusRequester = restoreDefaultFocusRequester,
                    isCheckingConnection = uiState.connectionCheck is ConnectionCheckState.Loading,
                    onCheckConnection = viewModel::onCheckConnection,
                    onSave = viewModel::onSave,
                    onRestoreDefault = viewModel::onRestoreDefault,
                )
            }
        }

        // Connection check result
        when (uiState.connectionCheck) {
            is ConnectionCheckState.Idle -> {}
            is ConnectionCheckState.Loading -> {
                Spacer(modifier = Modifier.height(12.dp))
                Row(verticalAlignment = Alignment.CenterVertically, modifier = Modifier.padding(start = 16.dp)) {
                    CircularProgressIndicator(
                        color = RommTvColors.Romm500,
                        modifier = Modifier.padding(end = 8.dp),
                    )
                    Text(stringResource(R.string.ui_checking_connection), color = RommTvColors.TextSecondary)
                }
            }
            is ConnectionCheckState.Success -> {
                Spacer(modifier = Modifier.height(12.dp))
                Row(verticalAlignment = Alignment.CenterVertically, modifier = Modifier.padding(start = 16.dp)) {
                    Icon(
                        imageVector = Icons.Filled.CheckCircle,
                        contentDescription = null,
                        tint = Color(0xFF4caf50),
                        modifier = Modifier.padding(end = 4.dp),
                    )
                    val version = (uiState.connectionCheck as ConnectionCheckState.Success).version
                    Text(
                        text = if (version != null) stringResource(R.string.ui_connected_server, version) else stringResource(R.string.ui_connected),
                        color = Color(0xFF4caf50),
                    )
                }
            }
            is ConnectionCheckState.Error -> {
                Spacer(modifier = Modifier.height(12.dp))
                Row(verticalAlignment = Alignment.CenterVertically, modifier = Modifier.padding(start = 16.dp)) {
                    Icon(
                        imageVector = Icons.Filled.Error,
                        contentDescription = null,
                        tint = Color(0xFFf44336),
                        modifier = Modifier.padding(end = 4.dp),
                    )
                    Text(
                        text = localizedMessage((uiState.connectionCheck as ConnectionCheckState.Error).message),
                        color = Color(0xFFf44336),
                    )
                }
            }
        }

        // Save feedback
        uiState.saveSuccessMessage?.let { msg ->
            Spacer(modifier = Modifier.height(12.dp))
            Row(verticalAlignment = Alignment.CenterVertically, modifier = Modifier.padding(start = 16.dp)) {
                Icon(
                    imageVector = Icons.Filled.CheckCircle,
                    contentDescription = null,
                    tint = Color(0xFF4caf50),
                    modifier = Modifier.padding(end = 4.dp),
                )
                Text(text = localizedMessage(msg), color = Color(0xFF4caf50))
            }
        }

        uiState.saveErrorMessage?.let { msg ->
            Spacer(modifier = Modifier.height(12.dp))
            Row(verticalAlignment = Alignment.CenterVertically, modifier = Modifier.padding(start = 16.dp)) {
                Icon(
                    imageVector = Icons.Filled.Error,
                    contentDescription = null,
                    tint = Color(0xFFf44336),
                    modifier = Modifier.padding(end = 4.dp),
                )
                Text(text = localizedMessage(msg), color = Color(0xFFf44336))
            }
        }

        Spacer(modifier = Modifier.height(32.dp))

        // ---- Session section (username/password + login) ----
        Text(
            text = stringResource(R.string.ui_session),
            style = MaterialTheme.typography.titleLarge,
            color = RommTvColors.Romm300,
            modifier = Modifier.padding(bottom = 8.dp),
        )

        SettingsInfoRow(
            label = stringResource(R.string.ui_username),
            value = uiState.currentUsername ?: stringResource(R.string.ui_not_logged_in),
        )

        Spacer(modifier = Modifier.height(12.dp))

        ControllerFriendlyTextField(
            value = uiState.usernameText,
            onValueChange = viewModel::onUsernameTextChanged,
            label = { Text(stringResource(R.string.ui_username), color = RommTvColors.TextSecondary) },
            singleLine = true,
            keyboardOptions = KeyboardOptions(imeAction = ImeAction.Next),
            keyboardActions = KeyboardActions(
                onNext = { focusManager.moveFocus(FocusDirection.Down) },
            ),
            modifier = Modifier
                .fillMaxWidth()
                .focusRequester(usernameFieldFocusRequester),
            colors = androidx.compose.material3.TextFieldDefaults.colors(
                focusedContainerColor = RommTvColors.NightLo,
                unfocusedContainerColor = RommTvColors.NightLo,
                focusedIndicatorColor = RommTvColors.Romm500,
                unfocusedIndicatorColor = RommTvColors.TextSecondary.copy(alpha = 0.3f),
            ),
            touchEditEnabled = profile.hasTouchscreen,
        )

        Spacer(modifier = Modifier.height(8.dp))

        ControllerFriendlyTextField(
            value = uiState.passwordText,
            onValueChange = viewModel::onPasswordTextChanged,
            label = { Text(stringResource(R.string.ui_password), color = RommTvColors.TextSecondary) },
            singleLine = true,
            visualTransformation = androidx.compose.ui.text.input.PasswordVisualTransformation(),
            keyboardOptions = KeyboardOptions(imeAction = ImeAction.Done),
            keyboardActions = KeyboardActions(
                onDone = { viewModel.onLogin() },
            ),
            modifier = Modifier
                .fillMaxWidth()
                .focusRequester(passwordFieldFocusRequester),
            colors = androidx.compose.material3.TextFieldDefaults.colors(
                focusedContainerColor = RommTvColors.NightLo,
                unfocusedContainerColor = RommTvColors.NightLo,
                focusedIndicatorColor = RommTvColors.Romm500,
                unfocusedIndicatorColor = RommTvColors.TextSecondary.copy(alpha = 0.3f),
            ),
            touchEditEnabled = profile.hasTouchscreen,
        )

        Spacer(modifier = Modifier.height(12.dp))

        val loggedIn = uiState.currentUsername != null

        FlowRow(
            horizontalArrangement = Arrangement.spacedBy(12.dp),
            verticalArrangement = Arrangement.spacedBy(8.dp),
        ) {
            SettingsActionButton(
                label = stringResource(R.string.ui_log_in_2),
                focusRequester = loginFocusRequester,
                isLoading = uiState.loginState is SettingsLoginState.Loading,
                onClick = viewModel::onLogin,
                modifier = Modifier.focusProperties {
                    down = if (loggedIn) logoutFocusRequester else filterToggleFocusRequester
                },
            )
            TvOutlinedButton(
                onClick = onSignInWithQrOrOidc,
                modifier = Modifier.focusProperties {
                    down = if (loggedIn) logoutFocusRequester else filterToggleFocusRequester
                },
            ) {
                Text(stringResource(R.string.ui_sign_in_with_qr_oidc))
            }
        }

        // Login feedback
        when (val loginState = uiState.loginState) {
            is SettingsLoginState.Success -> {
                Spacer(modifier = Modifier.height(12.dp))
                Row(verticalAlignment = Alignment.CenterVertically, modifier = Modifier.padding(start = 16.dp)) {
                    Icon(
                        imageVector = Icons.Filled.CheckCircle,
                        contentDescription = null,
                        tint = Color(0xFF4caf50),
                        modifier = Modifier.padding(end = 4.dp),
                    )
                    Text(stringResource(R.string.ui_logged_in), color = Color(0xFF4caf50))
                }
            }
            is SettingsLoginState.Error -> {
                Spacer(modifier = Modifier.height(12.dp))
                Row(verticalAlignment = Alignment.CenterVertically, modifier = Modifier.padding(start = 16.dp)) {
                    Icon(
                        imageVector = Icons.Filled.Error,
                        contentDescription = null,
                        tint = Color(0xFFf44336),
                        modifier = Modifier.padding(end = 4.dp),
                    )
                    Text(text = localizedMessage(loginState.message), color = Color(0xFFf44336))
                }
            }
            else -> {}
        }

        if (loggedIn) {
            Spacer(modifier = Modifier.height(8.dp))
            TvOutlinedButton(
                onClick = viewModel::onLogout,
                modifier = Modifier
                    .testTag("settings_logout")
                    .focusRequester(logoutFocusRequester)
                    .focusProperties {
                        up = loginFocusRequester
                        down = filterToggleFocusRequester
                    },
            ) {
                Text(stringResource(R.string.ui_log_out))
            }
        }

        Spacer(modifier = Modifier.height(24.dp))

        // ---- Library section ----
        Text(
            text = stringResource(R.string.ui_library),
            style = MaterialTheme.typography.titleLarge,
            color = RommTvColors.Romm300,
            modifier = Modifier.padding(bottom = 8.dp),
        )
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Column(modifier = Modifier.weight(1f)) {
                Text(text = stringResource(R.string.ui_hide_unsupported_system_games), color = RommTvColors.TextPrimary)
                Text(
                    text = stringResource(R.string.ui_hide_games_on_platforms_with_no_native),
                    style = MaterialTheme.typography.bodySmall,
                    color = RommTvColors.TextSecondary,
                )
            }
            TvSwitch(
                checked = uiState.hideUnsupportedSystems,
                onCheckedChange = viewModel::onHideUnsupportedSystemsChanged,
                modifier = Modifier
                    .focusRequester(filterToggleFocusRequester)
                    .focusProperties {
                        up = if (loggedIn) logoutFocusRequester else loginFocusRequester
                        down = streamableToggleFocusRequester
                    },
            )
        }

        Spacer(modifier = Modifier.height(16.dp))

        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Column(modifier = Modifier.weight(1f)) {
                Text(text = stringResource(R.string.ui_show_streamable_games), color = RommTvColors.TextPrimary)
                Text(
                    text = stringResource(R.string.ui_show_games_on_platforms_available_for_remote),
                    style = MaterialTheme.typography.bodySmall,
                    color = RommTvColors.TextSecondary,
                )
            }
            TvSwitch(
                checked = uiState.showStreamableGames,
                onCheckedChange = viewModel::onShowStreamableGamesChanged,
                modifier = Modifier
                    .focusRequester(streamableToggleFocusRequester)
                    .focusProperties {
                        up = filterToggleFocusRequester
                        down = themeFocusRequester
                    },
            )
        }

        Spacer(modifier = Modifier.height(24.dp))

        // ---- Theme section ----
        Text(
            text = stringResource(R.string.ui_theme),
            style = MaterialTheme.typography.titleLarge,
            color = RommTvColors.Romm300,
            modifier = Modifier.padding(bottom = 8.dp),
        )
        Text(
            text = stringResource(R.string.ui_choose_the_look_and_feel_of_the),
            style = MaterialTheme.typography.bodySmall,
            color = RommTvColors.TextSecondary,
            modifier = Modifier.padding(bottom = 12.dp),
        )
        TvButton(
            onClick = { showThemeDialog = true },
            modifier = Modifier
                .focusRequester(themeFocusRequester)
                .focusProperties {
                    up = streamableToggleFocusRequester
                    down = controllerSettingsFocusRequester
                },
        ) {
            Text(stringResource(R.string.ui_change_theme))
        }

        Text(
            text = stringResource(R.string.ui_current, localizedMessage(uiState.activeTheme.displayName)),
            style = MaterialTheme.typography.bodySmall,
            color = RommTvColors.TextSecondary,
            modifier = Modifier.padding(top = 8.dp),
        )

        if (showThemeDialog) {
            ThemePickerDialog(
                current = uiState.activeTheme,
                themes = RommTheme.entries,
                onSelect = { theme ->
                    viewModel.onThemeSelected(theme)
                    showThemeDialog = false
                },
                onDismiss = { showThemeDialog = false },
            )
        }

        Spacer(modifier = Modifier.height(24.dp))

        Text(
            text = stringResource(R.string.ui_controllers),
            style = MaterialTheme.typography.titleLarge,
            color = RommTvColors.Romm300,
            modifier = Modifier.padding(bottom = 8.dp),
        )
        Text(
            text = stringResource(R.string.ui_customize_controller_layouts_for_each_console),
            style = MaterialTheme.typography.bodySmall,
            color = RommTvColors.TextSecondary,
            modifier = Modifier.padding(bottom = 12.dp),
        )
        TvButton(
            onClick = onOpenControllerSettings,
            modifier = Modifier
                .focusRequester(controllerSettingsFocusRequester)
                .focusProperties {
                    up = themeFocusRequester
                    down = if (profile.hasTouchscreen) {
                        onScreenControllerSettingsFocusRequester
                    } else {
                        segaCdFocusRequester
                    }
                },
        ) {
            Text(stringResource(R.string.ui_controller_settings))
        }

        if (profile.hasTouchscreen) {
            Spacer(modifier = Modifier.height(8.dp))
            TvButton(
                onClick = onOpenOnScreenControllerSettings,
                modifier = Modifier
                    .focusRequester(onScreenControllerSettingsFocusRequester)
                    .focusProperties {
                        up = controllerSettingsFocusRequester
                        down = segaCdFocusRequester
                    },
            ) {
                Text(stringResource(R.string.ui_on_screen_controller_settings))
            }
        }

        Spacer(modifier = Modifier.height(24.dp))

        Text(
            text = stringResource(R.string.ui_bios_configuration),
            style = MaterialTheme.typography.titleLarge,
            color = RommTvColors.Romm300,
            modifier = Modifier.padding(bottom = 8.dp),
        )
        Text(
            text = stringResource(R.string.ui_select_bios_files_for_systems_that_require),
            style = MaterialTheme.typography.bodySmall,
            color = RommTvColors.TextSecondary,
            modifier = Modifier.padding(bottom = 12.dp),
        )
        TvOutlinedButton(
            onClick = onOpenSegaCdBios,
            modifier = Modifier
                .focusRequester(segaCdFocusRequester)
                .focusProperties {
                    up = if (profile.hasTouchscreen) {
                        onScreenControllerSettingsFocusRequester
                    } else {
                        controllerSettingsFocusRequester
                    }
                    down = playStationFocusRequester
                },
        ) {
            Text("Sega CD")
        }
        Spacer(modifier = Modifier.height(8.dp))
        TvOutlinedButton(
            onClick = onOpenPlayStationBios,
            modifier = Modifier
                .focusRequester(playStationFocusRequester)
                .focusProperties {
                    up = segaCdFocusRequester
                    down = verifySha1FocusRequester
                },
        ) {
            Text("PlayStation")
        }

        Spacer(modifier = Modifier.height(24.dp))

        // ---- Advanced section ----
        Text(
            text = stringResource(R.string.ui_advanced),
            style = MaterialTheme.typography.titleLarge,
            color = RommTvColors.Romm300,
            modifier = Modifier.padding(bottom = 8.dp),
        )
        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Column(modifier = Modifier.weight(1f)) {
                Text(text = stringResource(R.string.ui_verify_rom_integrity_sha_1_on_launch), color = RommTvColors.TextPrimary)
                Text(
                    text = stringResource(R.string.ui_re_check_each_roms_sha_1_hash),
                    style = MaterialTheme.typography.bodySmall,
                    color = RommTvColors.TextSecondary,
                )
            }
            TvSwitch(
                checked = uiState.verifySha1OnLaunch,
                onCheckedChange = viewModel::onVerifySha1OnLaunchChanged,
                modifier = Modifier
                    .focusRequester(verifySha1FocusRequester)
                    .focusProperties {
                        up = playStationFocusRequester
                        down = autocleanFocusRequester
                    },
            )
        }

        Spacer(modifier = Modifier.height(24.dp))

        Row(
            modifier = Modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.SpaceBetween,
            verticalAlignment = Alignment.CenterVertically,
        ) {
            Column(modifier = Modifier.weight(1f)) {
                Text(text = stringResource(R.string.ui_auto_clean_uploaded_saves), color = RommTvColors.TextPrimary)
                Text(
                    text = stringResource(R.string.ui_ask_the_server_to_keep_only_the),
                    style = MaterialTheme.typography.bodySmall,
                    color = RommTvColors.TextSecondary,
                )
            }
            TvSwitch(
                checked = uiState.autocleanSavesOnUpload,
                onCheckedChange = viewModel::onAutocleanSavesOnUploadChanged,
                modifier = Modifier
                    .focusRequester(autocleanFocusRequester)
                    .focusProperties {
                        up = verifySha1FocusRequester
                        down = if (profile.hasTouchscreen) {
                            onScreenControlsFocusRequester
                        } else {
                            licensesFocusRequester
                        }
                    },
            )
        }

        if (profile.hasTouchscreen) {
            Spacer(modifier = Modifier.height(24.dp))

            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically,
            ) {
                Column(modifier = Modifier.weight(1f)) {
                    Text(text = stringResource(R.string.ui_on_screen_game_controls), color = RommTvColors.TextPrimary)
                    Text(
                        text = stringResource(R.string.ui_show_touch_controls_during_gameplay_disable_if),
                        style = MaterialTheme.typography.bodySmall,
                        color = RommTvColors.TextSecondary,
                    )
                }
                TvSwitch(
                    checked = uiState.onScreenGameControlsEnabled,
                    onCheckedChange = viewModel::onOnScreenGameControlsChanged,
                    modifier = Modifier
                        .focusRequester(onScreenControlsFocusRequester)
                        .focusProperties {
                            up = autocleanFocusRequester
                            down = touchControlHapticsFocusRequester
                        },
                )
            }

            Spacer(modifier = Modifier.height(24.dp))

            Row(
                modifier = Modifier.fillMaxWidth(),
                horizontalArrangement = Arrangement.SpaceBetween,
                verticalAlignment = Alignment.CenterVertically,
            ) {
                Column(modifier = Modifier.weight(1f)) {
                    Text(text = stringResource(R.string.ui_touch_control_vibration), color = RommTvColors.TextPrimary)
                    Text(
                        text = stringResource(R.string.ui_provide_light_vibration_feedback_when_an_on),
                        style = MaterialTheme.typography.bodySmall,
                        color = RommTvColors.TextSecondary,
                    )
                }
                TvSwitch(
                    checked = uiState.touchControlHapticsEnabled,
                    onCheckedChange = viewModel::onTouchControlHapticsChanged,
                    modifier = Modifier
                        .focusRequester(touchControlHapticsFocusRequester)
                        .focusProperties {
                            up = onScreenControlsFocusRequester
                            down = licensesFocusRequester
                        },
                )
            }
        }

        Spacer(modifier = Modifier.height(24.dp))

        // ---- App info section (read-only) ----
        Text(
            text = stringResource(R.string.ui_app),
            style = MaterialTheme.typography.titleLarge,
            color = RommTvColors.Romm300,
            modifier = Modifier.padding(bottom = 8.dp),
        )

        SettingsInfoRow(
            label = stringResource(R.string.ui_version),
            value = uiState.appVersion,
        )

        Spacer(modifier = Modifier.height(24.dp))

        // Open-source licenses: a fused list of Google's auto-generated notices for every
        // Gradle/transitive dependency plus the vendored libretro core notices (assets),
        // rendered in a single "Open Source Licenses" dialog (Play Store attribution).
            TvButton(
                onClick = { showLicensesDialog = true },
                modifier = Modifier
                    .focusRequester(licensesFocusRequester)
                    .focusProperties {
                        up = if (profile.hasTouchscreen) {
                            touchControlHapticsFocusRequester
                        } else {
                            autocleanFocusRequester
                        }
                        down = privacyFocusRequester
                    },
            ) {
            Text(stringResource(R.string.ui_view_licenses))
        }

        Spacer(modifier = Modifier.height(8.dp))

        TvOutlinedButton(
            onClick = {
                privacyOpenError = false
                val intent = Intent(Intent.ACTION_VIEW, Uri.parse(PRIVACY_NOTICE_URL))
                try {
                    context.startActivity(intent)
                } catch (_: ActivityNotFoundException) {
                    privacyOpenError = true
                }
            },
            modifier = Modifier
                .focusRequester(privacyFocusRequester)
                .focusProperties { up = licensesFocusRequester },
        ) {
            Text(stringResource(R.string.ui_privacy_notice))
        }

        Text(
            text = PRIVACY_NOTICE_URL,
            style = MaterialTheme.typography.bodySmall,
            color = RommTvColors.TextSecondary,
            modifier = Modifier.padding(top = 8.dp),
        )

        if (privacyOpenError) {
            Text(
                text = stringResource(R.string.ui_no_web_browser_is_installed_open_the),
                style = MaterialTheme.typography.bodySmall,
                color = Color(0xFFf44336),
                modifier = Modifier.padding(top = 4.dp),
            )
        }

        if (showLicensesDialog) {
            LicensesDialog(onDismiss = { showLicensesDialog = false })
        }
    }
}

private const val PRIVACY_NOTICE_URL = "https://dev-duford.github.io/rommulus/privacy/"

@Composable
private fun SettingsServerActionButtons(
    checkConnectionFocusRequester: FocusRequester,
    saveFocusRequester: FocusRequester,
    restoreDefaultFocusRequester: FocusRequester,
    isCheckingConnection: Boolean,
    onCheckConnection: () -> Unit,
    onSave: () -> Unit,
    onRestoreDefault: () -> Unit,
) {
    SettingsActionButton(
        label = stringResource(R.string.ui_check_connection),
        focusRequester = checkConnectionFocusRequester,
        isLoading = isCheckingConnection,
        onClick = onCheckConnection,
    )
    TvButton(
        onClick = onSave,
        modifier = Modifier.focusRequester(saveFocusRequester),
    ) {
        Text(stringResource(R.string.ui_save))
    }
    TvOutlinedButton(
        onClick = onRestoreDefault,
        modifier = Modifier.focusRequester(restoreDefaultFocusRequester),
    ) {
        Text(stringResource(R.string.ui_restore_default))
    }
}

/** A button that shows a loading spinner when [isLoading] is true. */
@Composable
private fun SettingsActionButton(
    label: String,
    focusRequester: FocusRequester,
    isLoading: Boolean,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
) {
    TvOutlinedButton(
        onClick = onClick,
        enabled = !isLoading,
        modifier = modifier.focusRequester(focusRequester),
    ) {
        if (isLoading) {
            CircularProgressIndicator(
                color = RommTvColors.Romm500,
                modifier = Modifier.padding(end = 8.dp),
            )
        }
        Text(label)
    }
}

/** A read-only label/value row for informational settings. */
@Composable
private fun SettingsInfoRow(label: String, value: String) {
    if (currentDeviceProfile().usePortraitTouchLayout) {
        Column(
            modifier = Modifier
                .fillMaxWidth()
                .padding(vertical = 4.dp),
        ) {
            Text(text = label, color = RommTvColors.TextSecondary)
            Text(text = value, color = RommTvColors.TextPrimary)
        }
        return
    }

    Row(
        modifier = Modifier
            .fillMaxWidth()
            .padding(vertical = 4.dp),
        horizontalArrangement = Arrangement.SpaceBetween,
    ) {
        Text(text = label, color = RommTvColors.TextSecondary, modifier = Modifier.weight(1f))
        Text(text = value, color = RommTvColors.TextPrimary, modifier = Modifier.weight(1f))
    }
}

/**
 * Dialog listing the selectable [themes]. Selecting one applies it immediately
 * (theme updates in place) and dismisses the dialog. Mirrors the focus/back
 * handling of GameDetailErrorAlert in CollectionPickerDialog.kt.
 */
@Composable
private fun ThemePickerDialog(
    current: RommTheme,
    themes: List<RommTheme>,
    onSelect: (RommTheme) -> Unit,
    onDismiss: () -> Unit,
) {
    val firstFocusRequester = remember { FocusRequester() }
    var ready by remember { mutableStateOf(false) }
    Dialog(
        onDismissRequest = onDismiss,
        properties = DialogProperties(dismissOnBackPress = false, dismissOnClickOutside = false),
    ) {
        BackHandler { onDismiss() }
        Column(
            modifier = Modifier
                .fillMaxWidth()
                .clip(RoundedCornerShape(12.dp))
                .background(RommTvColors.NightHi)
                .padding(24.dp),
        ) {
            Text(
                text = stringResource(R.string.ui_theme),
                style = MaterialTheme.typography.titleLarge,
                color = RommTvColors.Romm300,
                modifier = Modifier.padding(bottom = 16.dp),
            )
            themes.forEachIndexed { index, theme ->
                val isSelected = theme == current
                val button: @Composable RowScope.() -> Unit = {
                    Text(localizedMessage(theme.displayName))
                    if (isSelected) {
                        Spacer(modifier = Modifier.width(8.dp))
                        Icon(
                            imageVector = Icons.Filled.CheckCircle,
                            contentDescription = stringResource(R.string.ui_current_theme),
                            tint = RommTvColors.Romm300,
                        )
                    }
                }
                if (isSelected) {
                    TvButton(
                        onClick = { onSelect(theme) },
                        modifier = Modifier
                            .fillMaxWidth()
                            .padding(bottom = 10.dp)
                            .then(
                                if (index == 0) Modifier.focusRequester(firstFocusRequester)
                                    .onGloballyPositioned { ready = true }
                                else Modifier,
                            ),
                        content = button,
                    )
                } else {
                    TvOutlinedButton(
                        onClick = { onSelect(theme) },
                        modifier = Modifier
                            .fillMaxWidth()
                            .padding(bottom = 10.dp)
                            .then(
                                if (index == 0) Modifier.focusRequester(firstFocusRequester)
                                    .onGloballyPositioned { ready = true }
                                else Modifier,
                            ),
                        content = button,
                    )
                }
            }
            Text(
                text = stringResource(R.string.ui_the_theme_updates_immediately),
                style = MaterialTheme.typography.bodySmall,
                color = RommTvColors.TextSecondary,
            )
        }
    }
    LaunchedEffect(ready) {
        if (ready) firstFocusRequester.requestFocus()
    }
}
