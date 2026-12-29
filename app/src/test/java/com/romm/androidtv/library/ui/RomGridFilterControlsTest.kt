package com.romm.androidtv.library.ui

import com.romm.androidtv.library.RomFilters
import com.romm.androidtv.library.RomSortOrder
import org.assertj.core.api.Assertions.assertThat
import org.junit.jupiter.api.Test

/**
 * The pure parts of the platform grid's filter controls: which chips describe the applied
 * filters, what removing one does, and how the release year boxes are read.
 */
class RomGridFilterControlsTest {

    @Test
    fun `no chips when nothing is filtered, including when only search or sort is set`() {
        assertThat(activeFilterChips(RomFilters())).isEmpty()
        assertThat(
            activeFilterChips(RomFilters(searchTerm = "mario", sort = RomSortOrder.RELEASE_NEWEST)),
        ).isEmpty()
    }

    @Test
    fun `every applied filter is spelled out, one chip per value, in dialog order`() {
        val filters = RomFilters(
            genres = setOf("Platform", "Puzzle"),
            developers = setOf("Konami"),
            publishers = setOf("Capcom"),
            franchises = setOf("Mega Man"),
            gameModes = setOf("Co-operative"),
            playerCounts = setOf("2"),
            ageRatings = setOf("E"),
            regions = setOf("USA"),
            languages = setOf("English"),
            releaseYearMin = 1991,
            releaseYearMax = 1994,
            minRating = 80,
            favoritesOnly = true,
            achievementsOnly = true,
        )

        assertThat(activeFilterChips(filters).map { it.label }).containsExactly(
            "Genre: Platform",
            "Genre: Puzzle",
            "Released: 1991 to 1994",
            "Rating: 80 or higher",
            "Developer: Konami",
            "Publisher: Capcom",
            "Franchise: Mega Man",
            "Players: 2",
            "Game mode: Co-operative",
            "Age rating: E",
            "Region: USA",
            "Language: English",
            "Favorites only",
            "Has RetroAchievements",
        )
    }

    @Test
    fun `the chip count matches the number of chips a user would expect per filter group`() {
        // One group (genre) with two values: the Filters pill says 1 group, the row shows 2 chips.
        val filters = RomFilters(genres = setOf("Platform", "Puzzle"))

        assertThat(filters.activeFilterCount).isEqualTo(1)
        assertThat(activeFilterChips(filters)).hasSize(2)
    }

    @Test
    fun `removing a chip switches off only that value`() {
        val filters = RomFilters(
            searchTerm = "mega",
            sort = RomSortOrder.RATING_HIGHEST,
            genres = setOf("Platform", "Puzzle"),
            developers = setOf("Konami"),
        )
        val puzzleChip = activeFilterChips(filters).single { it.label == "Genre: Puzzle" }

        assertThat(puzzleChip.remove(filters)).isEqualTo(
            RomFilters(
                searchTerm = "mega",
                sort = RomSortOrder.RATING_HIGHEST,
                genres = setOf("Platform"),
                developers = setOf("Konami"),
            ),
        )
    }

    @Test
    fun `removing each chip in turn ends with no filters left`() {
        var filters = RomFilters(
            genres = setOf("Platform", "Puzzle"),
            developers = setOf("Konami"),
            publishers = setOf("Capcom"),
            franchises = setOf("Mega Man"),
            gameModes = setOf("Co-operative"),
            playerCounts = setOf("2"),
            ageRatings = setOf("E"),
            regions = setOf("USA"),
            languages = setOf("English"),
            releaseYearMin = 1991,
            minRating = 70,
            favoritesOnly = true,
            achievementsOnly = true,
        )

        var guard = 0
        while (activeFilterChips(filters).isNotEmpty() && guard++ < 50) {
            filters = activeFilterChips(filters).first().remove(filters)
        }

        assertThat(filters).isEqualTo(RomFilters())
    }

    @Test
    fun `the release year chip describes open-ended ranges and clears both ends`() {
        val from = RomFilters(releaseYearMin = 1990)
        val until = RomFilters(releaseYearMax = 1995)
        val single = RomFilters(releaseYearMin = 1994, releaseYearMax = 1994)

        assertThat(activeFilterChips(from).single().label).isEqualTo("Released: 1990 or later")
        assertThat(activeFilterChips(until).single().label).isEqualTo("Released: 1995 or earlier")
        assertThat(activeFilterChips(single).single().label).isEqualTo("Released: 1994")
        assertThat(activeFilterChips(single).single().remove(single)).isEqualTo(RomFilters())
    }

    @Test
    fun `release year boxes - blank, junk and out-of-range entries mean no limit`() {
        assertThat(parseReleaseYearRange("", "")).isEqualTo(Pair(null, null))
        assertThat(parseReleaseYearRange(" 1991 ", "")).isEqualTo(Pair(1991, null))
        assertThat(parseReleaseYearRange("", "1994")).isEqualTo(Pair(null, 1994))
        assertThat(parseReleaseYearRange("19", "abcd")).isEqualTo(Pair(null, null))
        assertThat(parseReleaseYearRange("1800", "3000")).isEqualTo(Pair(null, null))
    }

    @Test
    fun `release year boxes - a reversed range is swapped instead of matching nothing`() {
        assertThat(parseReleaseYearRange("1995", "1990")).isEqualTo(Pair(1990, 1995))
        assertThat(parseReleaseYearRange("1990", "1995")).isEqualTo(Pair(1990, 1995))
    }
}
