package com.romm.androidtv.library

import okhttp3.OkHttpClient
import okhttp3.mockwebserver.MockResponse
import okhttp3.mockwebserver.MockWebServer
import org.assertj.core.api.Assertions.assertThat
import org.junit.jupiter.api.AfterEach
import org.junit.jupiter.api.BeforeEach
import org.junit.jupiter.api.DisplayName
import org.junit.jupiter.api.Test

/**
 * Verifies [LibraryApi.fetchRoms] builds the correct `GET /api/roms` query
 * parameters for each [RomQuery] variant and for pagination (`limit`/`offset`),
 * against a real HTTP request captured by [MockWebServer] rather than
 * inspecting URL-building internals directly.
 */
@DisplayName("LibraryApi.fetchRoms — query parameter building")
class LibraryApiFetchRomsTest {

    private lateinit var server: MockWebServer
    private lateinit var client: OkHttpClient

    @BeforeEach
    fun setUp() {
        server = MockWebServer()
        server.start(0)
        client = OkHttpClient.Builder().build()
    }

    @AfterEach
    fun tearDown() {
        server.shutdown()
    }

    private fun origin(): String = server.url("/").toString().removeSuffix("/")

    @Test
    fun `ByCollection sends collection_id and not a platform_ids or collections param`() {
        server.enqueue(MockResponse().setResponseCode(200).setBody("""{"items": [], "total": 0}"""))

        LibraryApi.fetchRoms(client, origin(), RomQuery.ByCollection(collectionId = 42))

        val recorded = server.takeRequest()
        assertThat(recorded.path).contains("collection_id=42")
        assertThat(recorded.path).doesNotContain("platform_ids")
    }

    @Test
    fun `ByPlatform sends platform_ids`() {
        server.enqueue(MockResponse().setResponseCode(200).setBody("""{"items": [], "total": 0}"""))

        LibraryApi.fetchRoms(client, origin(), RomQuery.ByPlatform(platformId = 7))

        val recorded = server.takeRequest()
        assertThat(recorded.path).contains("platform_ids=7")
        assertThat(recorded.path).doesNotContain("collection_id")
    }

    @Test
    fun `limit and offset are forwarded for pagination`() {
        server.enqueue(MockResponse().setResponseCode(200).setBody("""{"items": [], "total": 0}"""))

        LibraryApi.fetchRoms(client, origin(), RomQuery.ByPlatform(platformId = 7), limit = 40, offset = 80)

        val recorded = server.takeRequest()
        assertThat(recorded.path).contains("limit=40")
        assertThat(recorded.path).contains("offset=80")
    }

    @Test
    fun `offset defaults to 0 when not specified`() {
        server.enqueue(MockResponse().setResponseCode(200).setBody("""{"items": [], "total": 0}"""))

        LibraryApi.fetchRoms(client, origin(), RomQuery.RecentlyAdded)

        val recorded = server.takeRequest()
        assertThat(recorded.path).contains("offset=0")
    }

    @Test
    fun `RecentlyAdded uses order_by created_at desc`() {
        server.enqueue(MockResponse().setResponseCode(200).setBody("""{"items": [], "total": 0}"""))

        LibraryApi.fetchRoms(client, origin(), RomQuery.RecentlyAdded)

        val recorded = server.takeRequest()
        assertThat(recorded.path).contains("order_by=created_at")
        assertThat(recorded.path).contains("order_dir=desc")
    }

    @Test
    fun `ContinuePlaying sets last_played true and orders by last_played desc`() {
        server.enqueue(MockResponse().setResponseCode(200).setBody("""{"items": [], "total": 0}"""))

        LibraryApi.fetchRoms(client, origin(), RomQuery.ContinuePlaying)

        val recorded = server.takeRequest()
        assertThat(recorded.path).contains("last_played=true")
        assertThat(recorded.path).contains("order_by=last_played")
        assertThat(recorded.path).contains("order_dir=desc")
    }

    @Test
    fun `Favorites sets favorite true`() {
        server.enqueue(MockResponse().setResponseCode(200).setBody("""{"items": [], "total": 0}"""))

        LibraryApi.fetchRoms(client, origin(), RomQuery.Favorites)

        val recorded = server.takeRequest()
        assertThat(recorded.path).contains("favorite=true")
    }

    @Test
    fun `Search passes the query term as search_term`() {
        server.enqueue(MockResponse().setResponseCode(200).setBody("""{"items": [], "total": 0}"""))

        LibraryApi.fetchRoms(client, origin(), RomQuery.Search("Elder Scrolls"))

        val recorded = server.takeRequest()
        assertThat(recorded.path).contains("search_term=Elder%20Scrolls")
    }

    @Test
    fun `all variants include common base query parameters`() {
        val queries = listOf<RomQuery>(
            RomQuery.RecentlyAdded,
            RomQuery.ContinuePlaying,
            RomQuery.Favorites,
            RomQuery.Search("foo"),
            RomQuery.ByPlatform(1L),
            RomQuery.ByCollection(1L),
        )

        // Enqueue one response per variant so each request is consumed and asserted.
        queries.forEach {
            server.enqueue(MockResponse().setResponseCode(200).setBody("""{"items": [], "total": 0}"""))
        }

        queries.forEach { query ->
            LibraryApi.fetchRoms(client, origin(), query)
        }

        // Assert each recorded request individually.
        queries.forEach { _ ->
            val recorded = server.takeRequest()
            assertThat(recorded.path).contains("with_char_index=false")
            assertThat(recorded.path).contains("with_filter_values=false")
            assertThat(recorded.path).contains("with_rom_id_index=false")
            assertThat(recorded.path).contains("group_by_meta_id=true")
            assertThat(recorded.path).contains("limit=20")
            assertThat(recorded.path).contains("offset=0")
        }
    }

    @Test
    fun `sends group_by_meta_id=true so sibling rom versions collapse to one gallery entry`() {
        server.enqueue(MockResponse().setResponseCode(200).setBody("""{"items": [], "total": 0}"""))

        LibraryApi.fetchRoms(client, origin(), RomQuery.RecentlyAdded)

        val recorded = server.takeRequest()
        assertThat(recorded.path).contains("group_by_meta_id=true")
    }

    @Test
    fun `Search does not leak unrelated variant params like last_played or favorite`() {
        server.enqueue(MockResponse().setResponseCode(200).setBody("""{"items": [], "total": 0}"""))

        LibraryApi.fetchRoms(client, origin(), RomQuery.Search("test"))

        val recorded = server.takeRequest()
        assertThat(recorded.path).doesNotContain("last_played")
        assertThat(recorded.path).doesNotContain("favorite=true")
        assertThat(recorded.path).doesNotContain("platform_ids")
        assertThat(recorded.path).doesNotContain("collection_id")
    }

    // ---- Platform search, sort and filters ----

    private val emptyPage = """{"items": [], "total": 0}"""

    @Test
    fun `ByPlatform with default filters sends nothing beyond platform_ids`() {
        server.enqueue(MockResponse().setResponseCode(200).setBody(emptyPage))

        LibraryApi.fetchRoms(client, origin(), RomQuery.ByPlatform(platformId = 7, filters = RomFilters()))

        val url = server.takeRequest().requestUrl!!
        assertThat(url.queryParameterNames).containsExactlyInAnyOrder(
            "with_char_index",
            "with_filter_values",
            "with_rom_id_index",
            "group_by_meta_id",
            "limit",
            "offset",
            "platform_ids",
        )
    }

    @Test
    fun `ByPlatform search term is sent together with platform_ids`() {
        server.enqueue(MockResponse().setResponseCode(200).setBody(emptyPage))

        LibraryApi.fetchRoms(
            client,
            origin(),
            RomQuery.ByPlatform(platformId = 7, filters = RomFilters(searchTerm = "  super mario ")),
        )

        val url = server.takeRequest().requestUrl!!
        assertThat(url.queryParameter("platform_ids")).isEqualTo("7")
        assertThat(url.queryParameter("search_term")).isEqualTo("super mario")
        // No explicit order_by, so the server ranks search results by relevance.
        assertThat(url.queryParameterNames).doesNotContain("order_by", "order_dir")
    }

    @Test
    fun `ByPlatform sort order sends order_by and order_dir`() {
        server.enqueue(MockResponse().setResponseCode(200).setBody(emptyPage))
        server.enqueue(MockResponse().setResponseCode(200).setBody(emptyPage))

        LibraryApi.fetchRoms(
            client,
            origin(),
            RomQuery.ByPlatform(7, RomFilters(sort = RomSortOrder.RELEASE_NEWEST)),
        )
        LibraryApi.fetchRoms(
            client,
            origin(),
            RomQuery.ByPlatform(7, RomFilters(sort = RomSortOrder.RELEASE_OLDEST)),
        )

        val newest = server.takeRequest().requestUrl!!
        assertThat(newest.queryParameter("order_by")).isEqualTo("first_release_date")
        assertThat(newest.queryParameter("order_dir")).isEqualTo("desc")
        val oldest = server.takeRequest().requestUrl!!
        assertThat(oldest.queryParameter("order_by")).isEqualTo("first_release_date")
        assertThat(oldest.queryParameter("order_dir")).isEqualTo("asc")
    }

    @Test
    fun `ByPlatform multi-value filters repeat the parameter once per value`() {
        server.enqueue(MockResponse().setResponseCode(200).setBody(emptyPage))

        LibraryApi.fetchRoms(
            client,
            origin(),
            RomQuery.ByPlatform(
                platformId = 7,
                filters = RomFilters(
                    genres = setOf("Platform", "Role-playing (RPG)"),
                    developers = setOf("Nintendo EAD"),
                    publishers = setOf("Capcom"),
                    franchises = setOf("Mega Man"),
                    gameModes = setOf("Co-operative"),
                    playerCounts = setOf("2"),
                    ageRatings = setOf("E"),
                    regions = setOf("USA"),
                    languages = setOf("En"),
                ),
            ),
        )

        val url = server.takeRequest().requestUrl!!
        assertThat(url.queryParameterValues("genres")).containsExactly("Platform", "Role-playing (RPG)")
        assertThat(url.queryParameterValues("developers")).containsExactly("Nintendo EAD")
        assertThat(url.queryParameterValues("publishers")).containsExactly("Capcom")
        assertThat(url.queryParameterValues("franchises")).containsExactly("Mega Man")
        assertThat(url.queryParameterValues("game_modes")).containsExactly("Co-operative")
        assertThat(url.queryParameterValues("player_counts")).containsExactly("2")
        assertThat(url.queryParameterValues("age_ratings")).containsExactly("E")
        assertThat(url.queryParameterValues("regions")).containsExactly("USA")
        assertThat(url.queryParameterValues("languages")).containsExactly("En")
    }

    @Test
    fun `ByPlatform year range, minimum rating and toggles map to their parameters`() {
        server.enqueue(MockResponse().setResponseCode(200).setBody(emptyPage))

        LibraryApi.fetchRoms(
            client,
            origin(),
            RomQuery.ByPlatform(
                platformId = 7,
                filters = RomFilters(
                    releaseYearMin = 1991,
                    releaseYearMax = 1994,
                    minRating = 80,
                    favoritesOnly = true,
                    achievementsOnly = true,
                ),
            ),
        )

        val url = server.takeRequest().requestUrl!!
        assertThat(url.queryParameter("release_year_min")).isEqualTo("1991")
        assertThat(url.queryParameter("release_year_max")).isEqualTo("1994")
        assertThat(url.queryParameter("average_rating_min")).isEqualTo("80")
        assertThat(url.queryParameter("favorite")).isEqualTo("true")
        assertThat(url.queryParameter("has_ra")).isEqualTo("true")
    }

    @Test
    fun `fetchFilterValues asks for one platform's values and parses them`() {
        server.enqueue(
            MockResponse().setResponseCode(200).setBody(
                """{"genres": ["Shooter", "Platform"], "developers": ["Konami"], "platforms": [7]}""",
            ),
        )

        val result = LibraryApi.fetchFilterValues(client, origin(), platformId = 7)

        val url = server.takeRequest().requestUrl!!
        assertThat(url.encodedPath).isEqualTo("/api/roms/filter-values")
        assertThat(url.queryParameter("platform_ids")).isEqualTo("7")
        assertThat(url.queryParameter("group_by_meta_id")).isEqualTo("true")
        val options = (result as FilterOptionsResult.Success).options
        assertThat(options.genres).containsExactly("Platform", "Shooter")
        assertThat(options.developers).containsExactly("Konami")
        assertThat(options.publishers).isEmpty()
    }

    @Test
    fun `fetchFilterValues reports a missing endpoint as a failure instead of empty choices`() {
        server.enqueue(MockResponse().setResponseCode(404))

        val result = LibraryApi.fetchFilterValues(client, origin(), platformId = 7)

        assertThat(result).isInstanceOf(FilterOptionsResult.Failure::class.java)
    }

    @Test
    fun `parseFilterValues drops blanks and nulls, de-duplicates and sorts without regard to case`() {
        val options = LibraryApi.parseFilterValues(
            """{"genres": ["shooter", null, "", "Adventure", "shooter", " Puzzle "], "regions": null}""",
        )

        assertThat(options).isNotNull
        assertThat(options!!.genres).containsExactly("Adventure", "Puzzle", "shooter")
        assertThat(options.regions).isEmpty()
        assertThat(options.languages).isEmpty()
    }

    @Test
    fun `RomFilters counts filter groups and ignores search text and sort order`() {
        assertThat(RomFilters().activeFilterCount).isZero()
        assertThat(RomFilters().isActive).isFalse()
        assertThat(RomFilters(searchTerm = "zelda", sort = RomSortOrder.NAME_DESC).activeFilterCount).isZero()
        assertThat(RomFilters(searchTerm = "zelda").isActive).isTrue()
        assertThat(RomFilters(sort = RomSortOrder.NAME_DESC).isActive).isTrue()
        assertThat(
            RomFilters(
                genres = setOf("Platform", "Puzzle"),
                releaseYearMin = 1990,
                releaseYearMax = 1995,
                favoritesOnly = true,
            ).activeFilterCount,
        ).isEqualTo(3)
    }
}
