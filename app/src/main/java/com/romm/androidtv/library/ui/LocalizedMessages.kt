package com.romm.androidtv.library.ui

import android.content.Context
import androidx.compose.runtime.Composable
import androidx.compose.ui.platform.LocalContext
import com.romm.androidtv.R

/**
 * The shared presenters and domain models (also used by the desktop client)
 * expose fixed English text and have no access to Android resources. These
 * tables map that text to string resources at the point of display. Unknown
 * text, for example a message sent by the server, is shown unchanged.
 */
internal val presenterMessageResources: Map<String, Int> = mapOf(
    "Connecting to streaming container…" to R.string.msg_connecting_to_streaming_container,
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
    "Save Conflict" to R.string.msg_save_conflict,
    "Incompatible Save" to R.string.msg_incompatible_save,
    "Local" to R.string.msg_local,
    "Quarantined" to R.string.msg_quarantined,
    "Not reported" to R.string.msg_not_reported,
    "Unknown" to R.string.msg_unknown,
    "Both the local and server copies have changed since last sync." to R.string.msg_both_the_local_and_server_copies_have,
    "The downloaded save file does not match the expected SRAM size for this core. It may belong to a different emulator or ROM revision." to R.string.msg_the_downloaded_save_file_does_not_match,
    "The downloaded save has no recognized core provenance metadata. It cannot be safely adopted without manual verification." to R.string.msg_the_downloaded_save_has_no_recognized_core,
    "All controllers reset to defaults" to R.string.msg_all_controllers_reset_to_defaults,
    "Unmapped" to R.string.msg_unmapped,
    "Game controller" to R.string.msg_game_controller,
    "Primary" to R.string.msg_primary,
    "Secondary" to R.string.msg_secondary,
    "primary" to R.string.msg_primary_2,
    "secondary" to R.string.msg_secondary_2,
    "Disabled" to R.string.msg_disabled,
    "Reset to default (L3 + R3)" to R.string.msg_reset_to_default_l3_r3,
    "Controller shortcut disabled" to R.string.msg_controller_shortcut_disabled,
    "Autosave failed" to R.string.msg_autosave_failed,
    "Reset to default" to R.string.msg_reset_to_default,
    "Reset failed" to R.string.msg_reset_failed,
    "Latest save file" to R.string.msg_latest_save_file,
    "Start fresh (no save)" to R.string.msg_start_fresh_no_save,
    "Streaming container is currently busy" to R.string.msg_streaming_container_is_currently_busy,
    "Auto (Default)" to R.string.msg_auto_default,
    "1280 × 720 (16:9 — Default)" to R.string.msg_1280_720_16_9_default,
    "Ready to launch" to R.string.msg_ready_to_launch,
    "ROM not found on server" to R.string.msg_rom_not_found_on_server,
    "Session expired; please log in again" to R.string.msg_session_expired_please_log_in_again,
    "Network error" to R.string.msg_network_error,
    "network error" to R.string.msg_network_error_2,
    "server error" to R.string.msg_server_error,
    "tls error" to R.string.msg_tls_error,
    "TLS error" to R.string.msg_tls_error_2,
    "parse error" to R.string.msg_parse_error,
    "malformed response" to R.string.msg_malformed_response,
    "empty response body" to R.string.msg_empty_response_body,
    "http error" to R.string.msg_http_error,
    "not found" to R.string.msg_not_found,
    "auth expired" to R.string.msg_auth_expired,
    "origin not configured" to R.string.msg_origin_not_configured_2,
    "no server configured" to R.string.msg_no_server_configured,
    "unknown" to R.string.msg_unknown_2,
    "No active session" to R.string.msg_no_active_session,
    "No active session; cannot resolve conflict." to R.string.msg_no_active_session_cannot_resolve_conflict,
    "No conflict model available for resolution." to R.string.msg_no_conflict_model_available_for_resolution,
    "Crimson" to R.string.msg_crimson,
    "Monochrome" to R.string.msg_monochrome,
    "Light" to R.string.msg_light,
    "Olive Drab" to R.string.msg_olive_drab,
    "Europe (PAL)" to R.string.msg_europe_pal,
    "Europe (SCPH-5502)" to R.string.msg_europe_scph_5502,
    "Streamed Games" to R.string.msg_streamed_games,
    "Sega Systems" to R.string.msg_sega_systems,
    "Genesis, Master System, Game Gear, and Sega CD" to R.string.msg_genesis_master_system_game_gear_and_sega,
    "Pause Menu shortcut for remote streaming" to R.string.msg_pause_menu_shortcut_for_remote_streaming,
    "Pause Menu (hold both)" to R.string.msg_pause_menu_hold_both,
    "A Button" to R.string.msg_a_button,
    "B Button" to R.string.msg_b_button,
    "Booster" to R.string.msg_booster,
    "Boost" to R.string.msg_boost,
    "Fire" to R.string.msg_fire,
    "Trigger" to R.string.msg_trigger,
    "Menu" to R.string.msg_menu,
    "Hold Back to exit" to R.string.msg_hold_back_to_exit,
    "Circle" to R.string.msg_circle,
    "Cross" to R.string.msg_cross,
    "Square" to R.string.msg_square,
    "Triangle" to R.string.msg_triangle,
    "L Shoulder" to R.string.msg_l_shoulder,
    "R Shoulder" to R.string.msg_r_shoulder,
    "Z Trigger" to R.string.msg_z_trigger,
    "Enter" to R.string.msg_enter,
    "Left Trigger" to R.string.msg_left_trigger,
    "Right Trigger" to R.string.msg_right_trigger,
    "C-Up" to R.string.msg_c_up,
    "C-Down" to R.string.msg_c_down,
    "C-Left" to R.string.msg_c_left,
    "C-Right" to R.string.msg_c_right,
    "C-Stick X" to R.string.msg_c_stick_x,
    "Control Stick X" to R.string.msg_control_stick_x,
    "Control Stick Y" to R.string.msg_control_stick_y,
    "D-Pad Center" to R.string.msg_d_pad_center,
    "D-Pad X" to R.string.msg_d_pad_x,
    "D-Pad Y" to R.string.msg_d_pad_y,
    "D-Pad Up" to R.string.msg_d_pad_up,
    "Left Stick Up" to R.string.msg_left_stick_up,
    "Right Stick Up" to R.string.msg_right_stick_up,
    "D-Pad Down" to R.string.msg_d_pad_down,
    "Left Stick Down" to R.string.msg_left_stick_down,
    "Right Stick Down" to R.string.msg_right_stick_down,
    "D-Pad Left" to R.string.msg_d_pad_left,
    "Left Stick Left" to R.string.msg_left_stick_left,
    "Right Stick Left" to R.string.msg_right_stick_left,
    "D-Pad Right" to R.string.msg_d_pad_right,
    "Left Stick Right" to R.string.msg_left_stick_right,
    "Right Stick Right" to R.string.msg_right_stick_right,
    "Left Stick X" to R.string.msg_left_stick_x,
    "Right Stick X" to R.string.msg_right_stick_x,
    "Left Stick Y" to R.string.msg_left_stick_y,
    "Right Stick Y" to R.string.msg_right_stick_y,
)

/** English templates with `{1}` style placeholders, checked in order. */
internal val presenterMessageTemplates: List<Pair<String, Int>> = listOf(
    "{1} {2} mapping cleared" to R.string.msg_mapping_cleared,
    "{1} swapped with {2}" to R.string.msg_swapped_with,
    "{1} mapped to {2}" to R.string.msg_mapped_to,
    "Controller {1} reset to defaults" to R.string.msg_controller_reset_to_defaults,
    "Controller {1} mappings cleared" to R.string.msg_controller_mappings_cleared,
    "{1} button set to {2}" to R.string.msg_button_set_to,
    "{1} button cleared" to R.string.msg_button_cleared,
    "Button {1}" to R.string.msg_button,
    "Axis {1}" to R.string.msg_axis,
    "Key {1}" to R.string.msg_key,
    "Press {1}" to R.string.msg_press,
    "Hold {1} + {2}" to R.string.msg_hold,
    "{1} BIOS selected" to R.string.msg_bios_selected,
    "Couldn't load BIOS files ({1})." to R.string.msg_couldnt_load_bios_files,
    "BIOS download failed ({1})." to R.string.msg_bios_download_failed,
    "This save was quarantined ({1}) and cannot be auto-adopted. A separate compatibility or import decision is required." to R.string.msg_this_save_was_quarantined_and_cannot_be,
    "No approved emulator core for {1}" to R.string.msg_no_approved_emulator_core_for,
    "This ROM has {1} files; only single-file ROMs are supported" to R.string.msg_this_rom_has_files_only_single_file,
    "Archive format .{1} is not supported" to R.string.msg_archive_format_is_not_supported,
    "Could not extract ROM archive: {1}" to R.string.msg_could_not_extract_rom_archive,
    "Not enough storage space; need {1} KB, {2} KB available" to R.string.msg_not_enough_storage_space_need_kb_kb,
    "Download corrupted: {1}" to R.string.msg_download_corrupted,
    "Launch preparation failed: {1}" to R.string.msg_launch_preparation_failed,
    "Failed to load saves: {1}" to R.string.msg_failed_to_load_saves,
    "No local save replica found for ROM {1}." to R.string.msg_no_local_save_replica_found_for_rom,
    "Relaunch failed: {1}" to R.string.msg_relaunch_failed,
    "Resolution failed: {1}" to R.string.msg_resolution_failed,
    "Resolution error: {1}" to R.string.msg_resolution_error,
    "No approved core manifest for {1}" to R.string.msg_no_approved_core_manifest_for,
    "Core manifest incomplete for {1}" to R.string.msg_core_manifest_incomplete_for,
    "Save sync error: {1}" to R.string.msg_save_sync_error,
    "Save sync failed: {1}" to R.string.msg_save_sync_failed,
    "Save adopt error: {1}" to R.string.msg_save_adopt_error,
    "{1} ({2})" to R.string.msg_join,
    "{1} + {2}" to R.string.msg_join_2,
)

private val compiledTemplates: List<Pair<Regex, Int>> by lazy {
    presenterMessageTemplates.map { (template, resource) ->
        val pattern = template.split(Regex("""\{\d\}""")).joinToString("(.+)") { part ->
            if (part.isEmpty()) "" else Regex.escape(part)
        }
        Regex(pattern, RegexOption.DOT_MATCHES_ALL) to resource
    }
}

internal fun localizeMessage(context: Context, message: String): String =
    resolveMessage(message) { resource, arguments -> context.getString(resource, *arguments.toTypedArray()) }

/** Resource lookup without Android dependencies, so it can be unit tested. */
internal fun resolveMessage(message: String, getString: (Int, List<String>) -> String): String {
    presenterMessageResources[message]?.let { return getString(it, emptyList()) }
    for ((pattern, resource) in compiledTemplates) {
        val match = pattern.matchEntire(message) ?: continue
        val arguments = match.groupValues.drop(1).map { resolveMessage(it, getString) }
        return getString(resource, arguments)
    }
    return message
}

@Composable
internal fun localizedMessage(message: String): String = localizeMessage(LocalContext.current, message)
