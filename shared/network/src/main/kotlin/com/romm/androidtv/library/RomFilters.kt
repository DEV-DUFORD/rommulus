package com.romm.androidtv.library

/**
 * Sort orders offered above a platform's game grid. [orderBy]/[descending] map to
 * `GET /api/roms`'s `order_by`/`order_dir`.
 *
 * [NAME_ASC] deliberately sends no `order_by`: that is the server default (by name), and
 * it also lets the server rank by relevance while a search term is set, which an explicit
 * `order_by=name` would switch off.
 *
 * For the nullable sort columns (release date, rating, last played) the server already
 * places roms that lack a value last in either direction, so no client-side handling is
 * needed for games without metadata.
 */
enum class RomSortOrder(val orderBy: String?, val descending: Boolean) {
    NAME_ASC(null, false),
    NAME_DESC("name", true),
    RELEASE_NEWEST("first_release_date", true),
    RELEASE_OLDEST("first_release_date", false),
    RATING_HIGHEST("average_rating", true),
    RECENTLY_ADDED("created_at", true),
    RECENTLY_PLAYED("last_played", true),
}

/**
 * Search term, sort order and metadata filters applied to a platform's game grid
 * (see [RomQuery.ByPlatform]). Every value maps 1:1 onto a `GET /api/roms` query
 * parameter; the server combines different filters with AND, and several values of
 * one filter with OR (its default `*_logic=any`).
 *
 * The default instance adds no query parameters at all (see `LibraryApi.fetchRoms`), so an
 * unfiltered platform request is exactly what it was before filters existed.
 */
data class RomFilters(
    /** Trimmed text for `search_term`; blank means no search. */
    val searchTerm: String = "",
    val sort: RomSortOrder = RomSortOrder.NAME_ASC,
    val genres: Set<String> = emptySet(),
    val developers: Set<String> = emptySet(),
    val publishers: Set<String> = emptySet(),
    val franchises: Set<String> = emptySet(),
    val gameModes: Set<String> = emptySet(),
    val playerCounts: Set<String> = emptySet(),
    val ageRatings: Set<String> = emptySet(),
    val regions: Set<String> = emptySet(),
    val languages: Set<String> = emptySet(),
    /** Inclusive `release_year_min`/`release_year_max`. Setting either hides games with no release date. */
    val releaseYearMin: Int? = null,
    val releaseYearMax: Int? = null,
    /** `average_rating_min` on the server's 0 to 100 scale. Hides games with no rating. */
    val minRating: Int? = null,
    val favoritesOnly: Boolean = false,
    val achievementsOnly: Boolean = false,
) {
    /** Number of filter groups in use. Search text and sort order are not counted. */
    val activeFilterCount: Int
        get() = listOf(
            genres.isNotEmpty(),
            developers.isNotEmpty(),
            publishers.isNotEmpty(),
            franchises.isNotEmpty(),
            gameModes.isNotEmpty(),
            playerCounts.isNotEmpty(),
            ageRatings.isNotEmpty(),
            regions.isNotEmpty(),
            languages.isNotEmpty(),
            releaseYearMin != null || releaseYearMax != null,
            minRating != null,
            favoritesOnly,
            achievementsOnly,
        ).count { it }

    /** True when anything narrows or reorders the grid: a search term, a filter or a non-default sort. */
    val isActive: Boolean
        get() = searchTerm.isNotBlank() || activeFilterCount > 0 || sort != RomSortOrder.NAME_ASC
}

/**
 * The values a platform's filter lists can offer, from `GET /api/roms/filter-values`.
 * Each list holds only values that at least one game on that platform carries, so the
 * dialog never offers a choice that would return nothing by itself.
 */
data class RomFilterOptions(
    val genres: List<String> = emptyList(),
    val developers: List<String> = emptyList(),
    val publishers: List<String> = emptyList(),
    val franchises: List<String> = emptyList(),
    val gameModes: List<String> = emptyList(),
    val playerCounts: List<String> = emptyList(),
    val ageRatings: List<String> = emptyList(),
    val regions: List<String> = emptyList(),
    val languages: List<String> = emptyList(),
)
