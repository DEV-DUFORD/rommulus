package com.romm.androidtv.library

import com.romm.androidtv.emulation.model.CoreManifest
import com.romm.androidtv.emulation.model.ANDROID_CORE_ABIS

/**
 * Whether [platformSlug] (a RomM platform slug, e.g. "gb", "genesis") has at
 * least one native core approved in [CoreManifest] (LIBRETRO_REFACTOR.md
 * section 13, Phase 6: "For unsupported systems ... show a clear native
 * 'not supported yet' message"). This is the same resolution
 * [com.romm.androidtv.romm.RomRepository.stageForLaunch] uses reactively
 * after a failed Play attempt — this function lets the library/game-detail
 * UI check the same thing proactively, before the user presses Play.
 */
fun isPlatformNativelySupported(
    platformSlug: String,
    supportedAbis: Set<String> = ANDROID_CORE_ABIS,
): Boolean =
    platformSlug.isNotBlank() && CoreManifest.approvedEntries().any {
        it.supportedSystems.contains(platformSlug) && it.supportedAbis.any(supportedAbis::contains)
    }

/**
 * Filters out ROMs whose platform has no approved native core, when [hide]
 * is true — unless the platform is present in [extraSupportedSlugs] (e.g.
 * remote-streamable platforms when "Show streamable games" is enabled).
 */
fun List<LibraryRom>.filterUnsupportedIfHidden(
    hide: Boolean,
    supportedAbis: Set<String> = ANDROID_CORE_ABIS,
    extraSupportedSlugs: Set<String> = emptySet(),
): List<LibraryRom> =
    if (hide) {
        filter { rom ->
            isPlatformNativelySupported(rom.platformSlug, supportedAbis) ||
                (rom.platformSlug.isNotBlank() && rom.platformSlug.lowercase() in extraSupportedSlugs)
        }
    } else {
        this
    }

/**
 * Filters out platforms that have no approved native core, when [hide] is true —
 * unless the platform is present in [extraSupportedSlugs] (e.g. remote-streamable
 * platforms when "Show streamable games" is enabled).
 */
fun List<PlatformSummary>.filterUnsupportedPlatformsIfHidden(
    hide: Boolean,
    supportedAbis: Set<String> = ANDROID_CORE_ABIS,
    extraSupportedSlugs: Set<String> = emptySet(),
): List<PlatformSummary> =
    if (hide) {
        filter { platform ->
            isPlatformNativelySupported(platform.slug, supportedAbis) ||
                (platform.slug.isNotBlank() && platform.slug.lowercase() in extraSupportedSlugs)
        }
    } else {
        this
    }
