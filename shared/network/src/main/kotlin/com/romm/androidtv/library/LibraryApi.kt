@file:OptIn(ExperimentalStdlibApi::class)

package com.romm.androidtv.library

import com.romm.androidtv.network.RommOrigin
import com.romm.androidtv.romm.RommApiError
import com.squareup.moshi.JsonClass
import com.squareup.moshi.KotlinJsonAdapterFactory
import com.squareup.moshi.Moshi
import com.squareup.moshi.adapter
import okhttp3.HttpUrl
import okhttp3.HttpUrl.Companion.toHttpUrlOrNull
import okhttp3.MediaType.Companion.toMediaType
import okhttp3.MultipartBody
import okhttp3.OkHttpClient
import okhttp3.Request
import okhttp3.RequestBody.Companion.toRequestBody
import okhttp3.Response
import java.io.IOException

/**
 * Typed models and network calls for RomM's library-listing endpoints
 * (`GET /api/platforms`, `GET /api/roms`, `GET /api/collections`), used by
 * the native browsing UI (UI_REFACTOR.md). Response shapes were audited
 * against a live RomM 5+ server (`PlatformSchema`, `SimpleRomSchema`,
 * `CollectionSchema` in the reference backend) — only the fields this client
 * actually needs are modeled; every other field RomM returns is ignored by
 * Moshi's default lenient parsing.
 *
 * Deliberately separate from [com.romm.androidtv.romm.RommApi], which is
 * scoped to single-ROM metadata/launch, not list browsing.
 *
 * Following [com.romm.androidtv.romm.RommApi]'s existing convention: pure
 * JSON-parsing functions are separated from the network-call functions so
 * parsing logic is unit-testable without a live/mock server.
 */

sealed interface PlatformListResult {
    data class Success(val platforms: List<PlatformSummary>) : PlatformListResult
    data class Failure(val error: RommApiError, val httpCode: Int? = null) : PlatformListResult
}

sealed interface RomListResult {
    data class Success(val roms: List<LibraryRom>, val total: Int) : RomListResult
    data class Failure(val error: RommApiError, val httpCode: Int? = null) : RomListResult
}

sealed interface CollectionListResult {
    data class Success(val collections: List<CollectionSummary>) : CollectionListResult
    data class Failure(val error: RommApiError, val httpCode: Int? = null) : CollectionListResult
}

sealed interface RomDetailResult {
    data class Success(val rom: RomDetail) : RomDetailResult
    data class Failure(val error: RommApiError, val httpCode: Int? = null) : RomDetailResult
}

sealed interface FilterOptionsResult {
    data class Success(val options: RomFilterOptions) : FilterOptionsResult
    data class Failure(val error: RommApiError, val httpCode: Int? = null) : FilterOptionsResult
}

sealed interface CollectionMutationResult {
    data class Success(val collection: CollectionSummary) : CollectionMutationResult
    data class Failure(val error: RommApiError, val httpCode: Int?) : CollectionMutationResult
}

/** Selects which `GET /api/roms` shelf/query to run. */
sealed interface RomQuery {
    /** `order_by=created_at&order_dir=desc` */
    object RecentlyAdded : RomQuery

    /** `last_played=true&order_by=last_played&order_dir=desc` */
    object ContinuePlaying : RomQuery

    /** `favorite=true` */
    object Favorites : RomQuery

    /** `search_term=<query>` (not yet surfaced in the UI; reserved for a future search screen). */
    data class Search(val term: String) : RomQuery

    /**
     * `platform_ids=<id>` — powers `PlatformDetailScreen`. [filters] adds the screen's
     * search term, sort order and metadata filters (all optional, see [RomFilters]).
     */
    data class ByPlatform(val platformId: Long, val filters: RomFilters = RomFilters()) : RomQuery

    /** `collection_id=<id>` — powers `CollectionDetailScreen`. Verified live: distinct from the `collections`/`collection_ids` filters, which mean something else. */
    data class ByCollection(val collectionId: Long) : RomQuery
}

@JsonClass(generateAdapter = false)
internal data class PlatformJson(
    val id: Long = 0,
    val slug: String = "",
    val name: String = "",
    val custom_name: String? = null,
    val display_name: String? = null,
    val rom_count: Int = 0,
    val url_logo: String? = null,
)

@JsonClass(generateAdapter = false)
internal data class RomUserJson(
    val last_played: String? = null,
    val now_playing: Boolean = false,
)

@JsonClass(generateAdapter = false)
internal data class LibraryRomJson(
    val id: Long = 0,
    val name: String? = null,
    val fs_name_no_tags: String = "",
    val platform_display_name: String = "",
    val platform_slug: String = "",
    val path_cover_small: String? = null,
    val path_cover_large: String? = null,
    val url_cover: String? = null,
    val rom_user: RomUserJson? = null,
)

@JsonClass(generateAdapter = false)
internal data class RomsPageJson(
    val items: List<LibraryRomJson>? = null,
    val total: Int = 0,
)

/** `GET /api/roms/filter-values` — only the lists the filter dialog offers are modeled. */
@JsonClass(generateAdapter = false)
internal data class FilterValuesJson(
    val genres: List<String?>? = null,
    val developers: List<String?>? = null,
    val publishers: List<String?>? = null,
    val franchises: List<String?>? = null,
    val game_modes: List<String?>? = null,
    val player_counts: List<String?>? = null,
    val age_ratings: List<String?>? = null,
    val regions: List<String?>? = null,
    val languages: List<String?>? = null,
)

@JsonClass(generateAdapter = false)
internal data class CollectionJson(
    val id: Long = 0,
    val name: String = "",
    val rom_count: Int = 0,
    val rom_ids: List<Long>? = null,
    val is_public: Boolean = false,
    val is_favorite: Boolean = false,
    val is_virtual: Boolean = false,
    val is_smart: Boolean = false,
    val user_id: Long = 0,
    val owner_username: String = "",
    val path_cover_large: String? = null,
    val path_covers_large: List<String>? = null,
)

@JsonClass(generateAdapter = false)
internal data class RomMetadatumJson(
    val genres: List<String> = emptyList(),
    val companies: List<String> = emptyList(),
    val game_modes: List<String> = emptyList(),
    val player_count: String? = null,
    val first_release_date: Long? = null,
    val average_rating: Double? = null,
)

/** One entry in `RomDetailJson.sibling_roms` (`SiblingRomSchema` in the reference backend). */
@JsonClass(generateAdapter = false)
internal data class SiblingRomJson(
    val id: Long = 0,
    val name: String? = null,
    val fs_name_no_ext: String = "",
    val is_main_sibling: Boolean = false,
)

@JsonClass(generateAdapter = false)
internal data class RomVideoMetadataJson(
    val youtube_video_id: String? = null,
    val video_url: String? = null,
    val video_normalized_url: String? = null,
)

@JsonClass(generateAdapter = false)
internal data class RomDetailJson(
    val id: Long = 0,
    val name: String? = null,
    val fs_name_no_tags: String = "",
    /** The exact per-file name (tags like "(Disc 1)" kept, extension stripped) — distinguishes sibling versions that share the same `name`. */
    val fs_name_no_ext: String = "",
    val platform_display_name: String = "",
    val platform_slug: String = "",
    val summary: String? = null,
    val path_cover_small: String? = null,
    val path_cover_large: String? = null,
    val url_cover: String? = null,
    val merged_screenshots: List<String>? = null,
    val metadatum: RomMetadatumJson? = null,
    val regions: List<String>? = null,
    val languages: List<String>? = null,
    val fs_size_bytes: Long = 0,
    val rom_user: RomUserJson? = null,
    val sibling_roms: List<SiblingRomJson>? = null,
    val youtube_video_id: String? = null,
    val path_video: String? = null,
    val igdb_metadata: RomVideoMetadataJson? = null,
    val ss_metadata: RomVideoMetadataJson? = null,
    val launchbox_metadata: RomVideoMetadataJson? = null,
)

object LibraryApi {

    private val moshi = Moshi.Builder()
        .addLast(KotlinJsonAdapterFactory())
        .build()
    private val platformListAdapter = moshi.adapter<List<PlatformJson>>()
    private val romsPageAdapter = moshi.adapter<RomsPageJson>()
    private val collectionListAdapter = moshi.adapter<List<CollectionJson>>()
    private val collectionAdapter = moshi.adapter<CollectionJson>()
    private val romDetailAdapter = moshi.adapter<RomDetailJson>()
    private val filterValuesAdapter = moshi.adapter<FilterValuesJson>()

    // ---- Pure JSON parsing (unit-testable without a live server) ----

    /**
     * Parses the JSON body of `GET /api/platforms`. Icon paths are resolved
     * against [origin] since RomM serves its bundled platform glyphs
     * origin-relative (e.g. `/assets/platforms/gb.svg`). Returns null on any
     * malformed input.
     */
    fun parsePlatformList(body: String, origin: String): List<PlatformSummary>? {
        return try {
            val json = platformListAdapter.fromJson(body.trim()) ?: return null
            json.map {
                val iconCandidates = platformIconUrls(origin, it.slug)
                PlatformSummary(
                    id = it.id,
                    displayName = it.display_name?.takeIf { name -> name.isNotBlank() }
                        ?: it.custom_name?.takeIf { name -> name.isNotBlank() }
                        ?: it.name,
                    romCount = it.rom_count,
                    logoUrl = it.url_logo,
                    iconUrl = iconCandidates.firstOrNull(),
                    iconUrlCandidates = iconCandidates,
                    slug = it.slug,
                )
            }
        } catch (_: Exception) {
            null
        }
    }

    /**
     * Builds the ordered fallback chain of RomM's bundled platform icon URLs,
     * mirroring the webapp's own resolution order (`CachedPlatformIcon.vue`):
     * SVG first, then ICO, since not every platform has an SVG on file (e.g.
     * Sega CD/Saturn/Master System serve only `.ico`). Empty if [slug] is
     * blank or [origin] can't be parsed.
     */
    internal fun platformIconUrls(origin: String, slug: String): List<String> {
        if (slug.isBlank()) return emptyList()
        val normalizedOrigin = RommOrigin.parse(origin)?.toUrl() ?: origin.removeSuffix("/").takeIf { it.isNotBlank() } ?: return emptyList()
        return listOf("svg", "ico").map { ext -> "$normalizedOrigin/assets/platforms/$slug.$ext" }
    }

    /**
     * Builds the absolute URL for RomM's bundled platform SVG glyph (the same
     * icon set rendered by the webapp's Platforms grid), or null if [slug] is
     * blank or [origin] can't be parsed.
     */
    internal fun platformIconUrl(origin: String, slug: String): String? = platformIconUrls(origin, slug).firstOrNull()

    /**
     * Parses the JSON body of `GET /api/roms` (a `CustomLimitOffsetPage`). Cover
     * paths are resolved against [origin] since RomM returns them origin-relative
     * (e.g. `/assets/romm/resources/roms/14/277/cover/small.png?ts=...`).
     * Returns null on any malformed input.
     */
    fun parseRomsPage(body: String, origin: String): RomListResult.Success? {
        return try {
            val json = romsPageAdapter.fromJson(body.trim()) ?: return null
            val roms = json.items.orEmpty().map {
                LibraryRom(
                    id = it.id,
                    title = it.name?.takeIf { name -> name.isNotBlank() } ?: it.fs_name_no_tags,
                    platformDisplayName = it.platform_display_name,
                    platformSlug = it.platform_slug,
                    coverUrl = resolveCoverUrl(origin, it.path_cover_large ?: it.path_cover_small, it.url_cover),
                    lastPlayedIso = it.rom_user?.last_played,
                    nowPlaying = it.rom_user?.now_playing ?: false,
                )
            }
            RomListResult.Success(roms, json.total)
        } catch (_: Exception) {
            null
        }
    }

    /** Parses the JSON body of `GET /api/collections`. Returns null on any malformed input. */
    fun parseCollectionList(body: String, origin: String): List<CollectionSummary>? {
        return try {
            val json = collectionListAdapter.fromJson(body.trim()) ?: return null
            json.map { mapCollection(it, origin) }
        } catch (_: Exception) {
            null
        }
    }

    /** Parses a single collection JSON object (e.g. the body returned by the mutation endpoints). Returns null on any malformed input. */
    fun parseCollection(body: String, origin: String): CollectionSummary? {
        return try {
            collectionAdapter.fromJson(body.trim())?.let { mapCollection(it, origin) }
        } catch (_: Exception) {
            null
        }
    }

    /** Maps a raw [CollectionJson] into the domain [CollectionSummary], resolving cover paths against [origin]. */
    private fun mapCollection(json: CollectionJson, origin: String): CollectionSummary {
        return CollectionSummary(
            id = json.id,
            name = json.name,
            romCount = json.rom_count,
            coverUrl = resolveCoverUrl(
                origin,
                json.path_cover_large ?: json.path_covers_large?.firstOrNull(),
                null,
            ),
            romIds = json.rom_ids.orEmpty().toSet(),
            isPublic = json.is_public,
            isFavorite = json.is_favorite,
            isVirtual = json.is_virtual,
            isSmart = json.is_smart,
            userId = json.user_id,
            ownerUsername = json.owner_username,
        )
    }

    /**
     * Resolves a possibly origin-relative cover path to an absolute URL.
     * [relativePath] wins if present (RomM's own served asset); [absoluteFallback]
     * (e.g. an external metadata-provider CDN URL) is used only if there is no
     * relative path on file. Returns null if neither is present.
     */
    internal fun resolveCoverUrl(origin: String, relativePath: String?, absoluteFallback: String?): String? {
        if (!relativePath.isNullOrBlank()) {
            if (relativePath.startsWith("http://") || relativePath.startsWith("https://")) return relativePath
            val normalizedOrigin = RommOrigin.parse(origin)?.toUrl() ?: origin.removeSuffix("/")
            val path = if (relativePath.startsWith("/")) relativePath else "/$relativePath"
            return "$normalizedOrigin$path"
        }
        return absoluteFallback?.takeIf { it.isNotBlank() }
    }

    /**
     * Parses the JSON body of `GET /api/roms/{id}` (the full `RomSchema`).
     * Returns null on any malformed input.
     */
    fun parseRomDetail(body: String, origin: String): RomDetail? {
        return try {
            val json = romDetailAdapter.fromJson(body.trim()) ?: return null
            val metadatum = json.metadatum
            RomDetail(
                id = json.id,
                title = json.name?.takeIf { it.isNotBlank() } ?: json.fs_name_no_tags,
                platformDisplayName = json.platform_display_name,
                platformSlug = json.platform_slug,
                summary = json.summary?.takeIf { it.isNotBlank() },
                coverUrl = resolveCoverUrl(origin, json.path_cover_large ?: json.path_cover_small, json.url_cover),
                screenshotUrls = json.merged_screenshots.orEmpty().mapNotNull { resolveCoverUrl(origin, it, null) },
                genres = metadatum?.genres.orEmpty(),
                companies = metadatum?.companies.orEmpty(),
                gameModes = metadatum?.game_modes.orEmpty(),
                playerCount = metadatum?.player_count?.takeIf { it.isNotBlank() },
                firstReleaseDateEpochMillis = metadatum?.first_release_date,
                averageRating = metadatum?.average_rating?.toFloat(),
                regions = json.regions.orEmpty(),
                languages = json.languages.orEmpty(),
                fileSizeBytes = json.fs_size_bytes,
                lastPlayedIso = json.rom_user?.last_played,
                nowPlaying = json.rom_user?.now_playing ?: false,
                fileName = json.fs_name_no_ext,
                siblingRoms = json.sibling_roms.orEmpty().map {
                    SiblingRomInfo(
                        id = it.id,
                        title = it.name?.takeIf { name -> name.isNotBlank() } ?: it.fs_name_no_ext,
                        fileName = it.fs_name_no_ext,
                        isMainSibling = it.is_main_sibling,
                    )
                },
                youtubeVideoId = (json.youtube_video_id
                    ?: json.igdb_metadata?.youtube_video_id
                    ?: json.launchbox_metadata?.youtube_video_id)
                    ?.trim()
                    ?.takeIf { it.isNotBlank() },
                videoUrl = resolveCoverUrl(
                    origin,
                    json.path_video,
                    json.ss_metadata?.video_normalized_url
                        ?: json.ss_metadata?.video_url
                        ?: json.launchbox_metadata?.video_url,
                ),
            )
        } catch (_: Exception) {
            null
        }
    }

    // ---- Network calls ----

    /** `GET /api/platforms`. */
    fun fetchPlatforms(client: OkHttpClient, origin: String): PlatformListResult {
        if (origin.isBlank()) return PlatformListResult.Failure(RommApiError.ORIGIN_NOT_CONFIGURED)
        val url = originUrl(origin)?.newBuilder()
            ?.addPathSegment("api")
            ?.addPathSegment("platforms")
            ?.build()
            ?: return PlatformListResult.Failure(RommApiError.ORIGIN_NOT_CONFIGURED)

        val request = Request.Builder().url(url).get().build()
        return try {
            client.newCall(request).execute().use { response ->
                classifyResponse(response)?.let { return PlatformListResult.Failure(it, response.code) }
                val body = response.body?.string()
                val platforms = body?.let { parsePlatformList(it, origin) }
                if (platforms == null) PlatformListResult.Failure(RommApiError.PARSE_ERROR, response.code)
                else PlatformListResult.Success(platforms)
            }
        } catch (e: IOException) {
            PlatformListResult.Failure(classifyIOException(e))
        }
    }

    /** `GET /api/roms`, shaped by [query] (see [RomQuery]). [offset] enables pagination for detail-screen grids. */
    fun fetchRoms(client: OkHttpClient, origin: String, query: RomQuery, limit: Int = 20, offset: Int = 0): RomListResult {
        if (origin.isBlank()) return RomListResult.Failure(RommApiError.ORIGIN_NOT_CONFIGURED)
        val base = originUrl(origin)
            ?: return RomListResult.Failure(RommApiError.ORIGIN_NOT_CONFIGURED)

        val builder = base.newBuilder()
            .addPathSegment("api")
            .addPathSegment("roms")
            .addQueryParameter("with_char_index", "false")
            .addQueryParameter("with_filter_values", "false")
            .addQueryParameter("with_rom_id_index", "false")
            // Collapses sibling roms (multi-disc/region/revision versions of the same game,
            // grouped server-side by shared external metadata ID) down to one representative
            // entry per group, matching the webapp's default gallery behavior — otherwise e.g.
            // "Game (Disc 1)" and "Game (Disc 2)" would show as two separate library entries.
            // The representative rom still carries its own `sibling_roms` list (see
            // RomDetail.siblingRoms), which GameDetailScreen uses to offer "Choose Version".
            .addQueryParameter("group_by_meta_id", "true")
            .addQueryParameter("limit", limit.toString())
            .addQueryParameter("offset", offset.toString())

        when (query) {
            is RomQuery.RecentlyAdded -> {
                builder.addQueryParameter("order_by", "created_at")
                builder.addQueryParameter("order_dir", "desc")
            }
            is RomQuery.ContinuePlaying -> {
                builder.addQueryParameter("last_played", "true")
                builder.addQueryParameter("order_by", "last_played")
                builder.addQueryParameter("order_dir", "desc")
            }
            is RomQuery.Favorites -> {
                builder.addQueryParameter("favorite", "true")
            }
            is RomQuery.Search -> {
                builder.addQueryParameter("search_term", query.term)
            }
            is RomQuery.ByPlatform -> {
                builder.addQueryParameter("platform_ids", query.platformId.toString())
                appendFilters(builder, query.filters)
            }
            is RomQuery.ByCollection -> {
                builder.addQueryParameter("collection_id", query.collectionId.toString())
            }
        }

        val request = Request.Builder().url(builder.build()).get().build()
        return try {
            client.newCall(request).execute().use { response ->
                classifyResponse(response)?.let { return RomListResult.Failure(it, response.code) }
                val body = response.body?.string()
                val page = body?.let { parseRomsPage(it, origin) }
                page ?: RomListResult.Failure(RommApiError.PARSE_ERROR, response.code)
            }
        } catch (e: IOException) {
            RomListResult.Failure(classifyIOException(e))
        }
    }

    /**
     * Adds a platform grid's search term, sort order and filters to a `GET /api/roms` URL.
     * The default [RomFilters] adds nothing. Multi-value filters are sent the way RomM
     * expects them, as one repeated query parameter per value.
     */
    private fun appendFilters(builder: HttpUrl.Builder, filters: RomFilters) {
        filters.searchTerm.trim().takeIf { it.isNotEmpty() }?.let { builder.addQueryParameter("search_term", it) }
        filters.sort.orderBy?.let {
            builder.addQueryParameter("order_by", it)
            builder.addQueryParameter("order_dir", if (filters.sort.descending) "desc" else "asc")
        }
        fun addAll(name: String, values: Set<String>) = values.forEach { builder.addQueryParameter(name, it) }
        addAll("genres", filters.genres)
        addAll("developers", filters.developers)
        addAll("publishers", filters.publishers)
        addAll("franchises", filters.franchises)
        addAll("game_modes", filters.gameModes)
        addAll("player_counts", filters.playerCounts)
        addAll("age_ratings", filters.ageRatings)
        addAll("regions", filters.regions)
        addAll("languages", filters.languages)
        filters.releaseYearMin?.let { builder.addQueryParameter("release_year_min", it.toString()) }
        filters.releaseYearMax?.let { builder.addQueryParameter("release_year_max", it.toString()) }
        filters.minRating?.let { builder.addQueryParameter("average_rating_min", it.toString()) }
        if (filters.favoritesOnly) builder.addQueryParameter("favorite", "true")
        if (filters.achievementsOnly) builder.addQueryParameter("has_ra", "true")
    }

    /**
     * Parses a `GET /api/roms/filter-values` body. Blank entries are dropped and each list
     * is de-duplicated and sorted case-insensitively, so the dialog can use the values as
     * list keys and show them in a stable order whatever order the server returned.
     */
    fun parseFilterValues(body: String): RomFilterOptions? {
        return try {
            val json = filterValuesAdapter.fromJson(body.trim()) ?: return null
            fun clean(values: List<String?>?): List<String> = values.orEmpty()
                .mapNotNull { it?.trim()?.takeIf { value -> value.isNotEmpty() } }
                .distinct()
                .sortedWith(String.CASE_INSENSITIVE_ORDER)
            RomFilterOptions(
                genres = clean(json.genres),
                developers = clean(json.developers),
                publishers = clean(json.publishers),
                franchises = clean(json.franchises),
                gameModes = clean(json.game_modes),
                playerCounts = clean(json.player_counts),
                ageRatings = clean(json.age_ratings),
                regions = clean(json.regions),
                languages = clean(json.languages),
            )
        } catch (_: Exception) {
            null
        }
    }

    /**
     * `GET /api/roms/filter-values?platform_ids=<id>` — the filter choices that exist on one
     * platform. Sent with the same `group_by_meta_id=true` as [fetchRoms] so the values
     * describe the grid the user is actually looking at.
     */
    fun fetchFilterValues(client: OkHttpClient, origin: String, platformId: Long): FilterOptionsResult {
        if (origin.isBlank()) return FilterOptionsResult.Failure(RommApiError.ORIGIN_NOT_CONFIGURED)
        val url = originUrl(origin)?.newBuilder()
            ?.addPathSegment("api")
            ?.addPathSegment("roms")
            ?.addPathSegment("filter-values")
            ?.addQueryParameter("platform_ids", platformId.toString())
            ?.addQueryParameter("group_by_meta_id", "true")
            ?.build()
            ?: return FilterOptionsResult.Failure(RommApiError.ORIGIN_NOT_CONFIGURED)

        val request = Request.Builder().url(url).get().build()
        return try {
            client.newCall(request).execute().use { response ->
                classifyResponse(response)?.let { return FilterOptionsResult.Failure(it, response.code) }
                val body = response.body?.string()
                val options = body?.let { parseFilterValues(it) }
                if (options == null) FilterOptionsResult.Failure(RommApiError.PARSE_ERROR, response.code)
                else FilterOptionsResult.Success(options)
            }
        } catch (e: IOException) {
            FilterOptionsResult.Failure(classifyIOException(e))
        }
    }

    /** `GET /api/collections`. */
    fun fetchCollections(client: OkHttpClient, origin: String): CollectionListResult {
        if (origin.isBlank()) return CollectionListResult.Failure(RommApiError.ORIGIN_NOT_CONFIGURED)
        val url = originUrl(origin)?.newBuilder()
            ?.addPathSegment("api")
            ?.addPathSegment("collections")
            ?.build()
            ?: return CollectionListResult.Failure(RommApiError.ORIGIN_NOT_CONFIGURED)

        val request = Request.Builder().url(url).get().build()
        return try {
            client.newCall(request).execute().use { response ->
                classifyResponse(response)?.let { return CollectionListResult.Failure(it, response.code) }
                val body = response.body?.string()
                val collections = body?.let { parseCollectionList(it, origin) }
                if (collections == null) CollectionListResult.Failure(RommApiError.PARSE_ERROR, response.code)
                else CollectionListResult.Success(collections)
            }
        } catch (e: IOException) {
            CollectionListResult.Failure(classifyIOException(e))
        }
    }

    /** `GET /api/roms/{id}` — full detail for `GameDetailScreen`. */
    fun fetchRomDetail(client: OkHttpClient, origin: String, romId: Long): RomDetailResult {
        if (origin.isBlank()) return RomDetailResult.Failure(RommApiError.ORIGIN_NOT_CONFIGURED)
        val url = originUrl(origin)?.newBuilder()
            ?.addPathSegment("api")
            ?.addPathSegment("roms")
            ?.addPathSegment(romId.toString())
            ?.build()
            ?: return RomDetailResult.Failure(RommApiError.ORIGIN_NOT_CONFIGURED)

        val request = Request.Builder().url(url).get().build()
        return try {
            client.newCall(request).execute().use { response ->
                classifyResponse(response)?.let { return RomDetailResult.Failure(it, response.code) }
                val body = response.body?.string()
                val rom = body?.let { parseRomDetail(it, origin) }
                if (rom == null) RomDetailResult.Failure(RommApiError.PARSE_ERROR, response.code)
                else RomDetailResult.Success(rom)
            }
        } catch (e: IOException) {
            RomDetailResult.Failure(classifyIOException(e))
        }
    }

    /** `POST /api/collections` — creates a new collection. */
    fun createCollection(client: OkHttpClient, origin: String, name: String, isFavorite: Boolean): CollectionMutationResult {
        if (origin.isBlank()) return CollectionMutationResult.Failure(RommApiError.ORIGIN_NOT_CONFIGURED, null)
        val url = originUrl(origin)?.newBuilder()
            ?.addPathSegment("api")
            ?.addPathSegment("collections")
            ?.addQueryParameter("is_public", "false")
            ?.addQueryParameter("is_favorite", isFavorite.toString())
            ?.build()
            ?: return CollectionMutationResult.Failure(RommApiError.ORIGIN_NOT_CONFIGURED, null)

        val body = MultipartBody.Builder()
            .setType(MultipartBody.FORM)
            .addFormDataPart("name", name.trim())
            .build()
        val request = Request.Builder()
            .url(url)
            .apply { csrfTokenFor(client, url)?.let { header("X-CSRFToken", it) } }
            .post(body)
            .build()
        return executeMutation(client, request, origin)
    }

    /** `POST /api/collections/{collectionId}/roms` — adds a rom to a collection. */
    fun addRomToCollection(client: OkHttpClient, origin: String, collectionId: Long, romId: Long): CollectionMutationResult {
        return membershipMutation(client, origin, collectionId, romId, add = true)
    }

    /** `DELETE /api/collections/{collectionId}/roms` — removes a rom from a collection. */
    fun removeRomFromCollection(client: OkHttpClient, origin: String, collectionId: Long, romId: Long): CollectionMutationResult {
        return membershipMutation(client, origin, collectionId, romId, add = false)
    }

    /** Shared implementation for add/remove rom membership (same path, same JSON body, different verb). */
    private fun membershipMutation(
        client: OkHttpClient,
        origin: String,
        collectionId: Long,
        romId: Long,
        add: Boolean,
    ): CollectionMutationResult {
        if (origin.isBlank()) return CollectionMutationResult.Failure(RommApiError.ORIGIN_NOT_CONFIGURED, null)
        val url = originUrl(origin)?.newBuilder()
            ?.addPathSegment("api")
            ?.addPathSegment("collections")
            ?.addPathSegment(collectionId.toString())
            ?.addPathSegment("roms")
            ?.build()
            ?: return CollectionMutationResult.Failure(RommApiError.ORIGIN_NOT_CONFIGURED, null)

        val jsonBody = """{"rom_ids":[$romId]}"""
        val body = jsonBody.toRequestBody("application/json".toMediaType())
        val request = Request.Builder()
            .url(url)
            .apply {
                csrfTokenFor(client, url)?.let { header("X-CSRFToken", it) }
                if (add) post(body) else delete(body)
            }
            .build()
        return executeMutation(client, request, origin)
    }

    private fun executeMutation(client: OkHttpClient, request: Request, origin: String): CollectionMutationResult {
        return try {
            client.newCall(request).execute().use { response ->
                classifyResponse(response)?.let { return CollectionMutationResult.Failure(it, response.code) }
                val body = response.body?.string()
                val collection = body?.let { parseCollection(it, origin) }
                if (collection == null) CollectionMutationResult.Failure(RommApiError.PARSE_ERROR, response.code)
                else CollectionMutationResult.Success(collection)
            }
        } catch (e: IOException) {
            CollectionMutationResult.Failure(classifyIOException(e), null)
        }
    }

    private fun originUrl(origin: String): HttpUrl? {
        val normalizedOrigin = RommOrigin.parse(origin)?.toUrl() ?: origin.removeSuffix("/")
        return normalizedOrigin.toHttpUrlOrNull()
    }

    /**
     * Reads the `romm_csrftoken` cookie value for [url] out of [client]'s cookie jar, if
     * present. Cookie-authenticated mutating requests (POST/DELETE/etc.) require this value
     * echoed back as the `X-CSRFToken` header or the server rejects them with 403 — same
     * contract as [com.romm.androidtv.romm.RommSyncApi]'s CSRF-protected endpoints.
     */
    private fun csrfTokenFor(client: OkHttpClient, url: HttpUrl): String? =
        client.cookieJar.loadForRequest(url)
            .firstOrNull { it.name == "romm_csrftoken" }
            ?.value

    private fun classifyResponse(response: Response): RommApiError? {
        return when {
            response.isSuccessful -> null
            response.code == 401 -> RommApiError.AUTH_EXPIRED
            response.code == 404 -> RommApiError.NOT_FOUND
            else -> RommApiError.SERVER_ERROR
        }
    }

    private fun classifyIOException(e: IOException): RommApiError {
        val cause = e.cause ?: e
        return if (e is javax.net.ssl.SSLException ||
            cause is javax.net.ssl.SSLException ||
            cause.javaClass.name.contains("SSL", ignoreCase = true)
        ) {
            RommApiError.TLS_ERROR
        } else {
            RommApiError.NETWORK_ERROR
        }
    }
}
