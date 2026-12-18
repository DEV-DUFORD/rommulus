package com.romm.androidtv.library.ui

import androidx.compose.runtime.Composable
import androidx.compose.ui.res.stringResource
import com.romm.androidtv.R

/**
 * The shared presenters (also used by the desktop client) expose fixed English
 * messages and have no access to Android resources. This maps those literals to
 * string resources at the point of display. Unknown or dynamic text (for
 * example a message sent by the server) is shown unchanged.
 */
internal val presenterMessageResources: Map<String, Int> = mapOf(
    "Please enter a collection name" to R.string.msg_please_enter_a_collection_name,
    "Collection name must be 400 characters or fewer" to R.string.msg_collection_name_must_be_400_characters_or,
    "A collection with that name already exists" to R.string.msg_a_collection_with_that_name_already_exists,
    "Sorry, we are unable to create that collection right now, please try again later" to R.string.msg_sorry_we_are_unable_to_create_that,
    "Session expired; log in again to load BIOS files." to R.string.msg_session_expired_log_in_again_to_load,
    "Session expired; log in again." to R.string.msg_session_expired_log_in_again,
    "Not enough storage to download this BIOS." to R.string.msg_not_enough_storage_to_download_this_bios,
    "BIOS download failed verification." to R.string.msg_bios_download_failed_verification,
    "This BIOS is no longer available on the server." to R.string.msg_this_bios_is_no_longer_available_on,
    "Choose a verified BIOS from your RomM server. USA is used by default." to R.string.msg_choose_a_verified_bios_from_your_romm,
    "Choose a BIOS from your RomM server. USA SCPH-5501 is used by default." to R.string.msg_choose_a_bios_from_your_romm_server,
    "No Sega CD BIOS files are available. Ask your server administrator to upload one." to R.string.msg_no_sega_cd_bios_files_are_available,
    "No PlayStation BIOS files are available. Ask your server administrator to upload one." to R.string.msg_no_playstation_bios_files_are_available_ask,
    "Unverified BIOS" to R.string.msg_unverified_bios,
    "Fix the server address before saving" to R.string.msg_fix_the_server_address_before_saving,
    "Server updated — session cleared, please log in" to R.string.msg_server_updated_session_cleared_please_log_in,
    "Saved" to R.string.msg_saved,
    "No changes" to R.string.msg_no_changes,
    "Restored to build default — session cleared, please log in" to R.string.msg_restored_to_build_default_session_cleared_please,
    "Restored to build default" to R.string.msg_restored_to_build_default,
    "Username and password are required" to R.string.msg_username_and_password_are_required,
    "Fix the server address before logging in" to R.string.msg_fix_the_server_address_before_logging_in,
    "Invalid username or password" to R.string.msg_invalid_username_or_password,
    "Server error during login" to R.string.msg_server_error_during_login,
    "Network unreachable" to R.string.msg_network_unreachable,
    "TLS / certificate error" to R.string.msg_tls_certificate_error,
    "Server unreachable after login" to R.string.msg_server_unreachable_after_login,
    "Login could not be verified" to R.string.msg_login_could_not_be_verified,
    "Origin not configured" to R.string.msg_origin_not_configured,
    "Login is not available on this server" to R.string.msg_login_is_not_available_on_this_server,
    "Server address is required" to R.string.msg_server_address_is_required,
    "Only HTTP and HTTPS schemes are supported" to R.string.msg_only_http_and_https_schemes_are_supported,
    "Host is required" to R.string.msg_host_is_required,
    "Public HTTP origins are not allowed; use HTTPS or a private LAN address" to R.string.msg_public_http_origins_are_not_allowed_use,
    "Invalid URL format" to R.string.msg_invalid_url_format,
    "HTTP error from server" to R.string.msg_http_error_from_server,
    "Invalid response format" to R.string.msg_invalid_response_format,
)

@Composable
internal fun localizedMessage(message: String): String =
    presenterMessageResources[message]?.let { stringResource(it) } ?: message
