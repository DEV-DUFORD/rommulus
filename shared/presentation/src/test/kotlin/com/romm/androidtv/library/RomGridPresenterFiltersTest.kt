package com.romm.androidtv.library

import com.romm.androidtv.romm.RommApiError
import kotlinx.coroutines.ExperimentalCoroutinesApi
import kotlinx.coroutines.test.StandardTestDispatcher
import kotlinx.coroutines.test.TestCoroutineScheduler
import kotlinx.coroutines.test.TestScope
import org.assertj.core.api.Assertions.assertThat
import org.junit.jupiter.api.BeforeEach
import org.junit.jupiter.api.DisplayName
import org.junit.jupiter.api.Test

/**
 * JVM unit tests for the search box, sort order and filters of a platform grid
 * ([RomGridPresenter.filterState]). The presenter runs on a virtual-time
 * [StandardTestDispatcher], so the 300ms search debounce is driven deterministically.
 *
 * The mock repository records every query it is asked for, which is what these tests
 * assert on: the point of the feature is that a platform grid's requests carry the
 * platform id *and* the search term/filters together.
 */
@OptIn(ExperimentalCoroutinesApi::class)
@DisplayName("RomGridPresenter — platform search, sort and filters")
class RomGridPresenterFiltersTest {

    private class RecordingRepository : LibraryRepository {
        val romQueries = mutableListOf<Pair<RomQuery, Int>>()
        val filterOptionRequests = mutableListOf<Long>()
        var total = 100
        var pageSize = 40
        var filterOptionsResult: LibraryResult<RomFilterOptions> =
            LibraryResult.Success(RomFilterOptions(genres = listOf("Platform", "Puzzle")))

        override suspend fun fetchRomsPage(query: RomQuery, limit: Int, offset: Int): LibraryResult<RomPage> {
            romQueries.add(query to offset)
            val roms = List(minOf(pageSize, maxOf(0, total - offset))) { i ->
                LibraryRom(
                    id = (offset + i + 1).toLong(),
                    title = "Rom ${offset + i + 1}",
                    platformDisplayName = "Platform",
                    coverUrl = null,
                    lastPlayedIso = null,
                    nowPlaying = false,
                )
            }
            return LibraryResult.Success(RomPage(roms = roms, total = total))
        }

        override suspend fun fetchFilterOptions(platformId: Long): LibraryResult<RomFilterOptions> {
            filterOptionRequests.add(platformId)
            return filterOptionsResult
        }

        override suspend fun fetchRecentlyAdded(limit: Int) = LibraryResult.Failure(RommApiError.NETWORK_ERROR)
        override suspend fun fetchContinuePlaying(limit: Int) = LibraryResult.Failure(RommApiError.NETWORK_ERROR)
        override suspend fun fetchFavorites(limit: Int) = LibraryResult.Failure(RommApiError.NETWORK_ERROR)
        override suspend fun fetchPlatforms() = LibraryResult.Failure(RommApiError.NETWORK_ERROR)
        override suspend fun fetchCollections() = LibraryResult.Failure(RommApiError.NETWORK_ERROR)
        override suspend fun fetchRomDetail(romId: Long) = LibraryResult.Failure(RommApiError.NETWORK_ERROR)
    }

    private lateinit var scheduler: TestCoroutineScheduler
    private lateinit var scope: TestScope
    private lateinit var repo: RecordingRepository

    @BeforeEach
    fun setUp() {
        scope = TestScope(StandardTestDispatcher())
        scheduler = scope.testScheduler
        repo = RecordingRepository()
    }

    private fun platformPresenter(platformId: Long = 7): RomGridPresenter {
        val presenter = RomGridPresenter(
            scope = scope,
            repository = repo,
            query = RomQuery.ByPlatform(platformId),
            hideUnsupportedSystems = { false },
        )
        scheduler.runCurrent() // the constructor's initial refresh
        return presenter
    }

    private fun lastQuery(): RomQuery.ByPlatform = repo.romQueries.last().first as RomQuery.ByPlatform

    @Test
    fun `a platform grid starts unfiltered and offers filters`() {
        val presenter = platformPresenter()

        assertThat(presenter.supportsFilters).isTrue()
        assertThat(repo.romQueries).containsExactly(RomQuery.ByPlatform(7) to 0)
        assertThat(presenter.filterState.value).isEqualTo(RomGridFilterUiState())
    }

    @Test
    fun `typing searches inside the platform after the debounce, not before`() {
        val presenter = platformPresenter()

        presenter.onSearchTextChanged("mar")
        presenter.onSearchTextChanged("mario")
        scheduler.advanceTimeBy(299)
        scheduler.runCurrent()
        assertThat(repo.romQueries).hasSize(1) // still only the initial load

        scheduler.advanceTimeBy(1)
        scheduler.runCurrent()

        assertThat(repo.romQueries).hasSize(2) // one request for both keystrokes
        assertThat(lastQuery().platformId).isEqualTo(7)
        assertThat(lastQuery().filters.searchTerm).isEqualTo("mario")
    }

    @Test
    fun `the search box keeps the text exactly as typed while the applied term is trimmed`() {
        val presenter = platformPresenter()

        presenter.onSearchTextChanged(" final fantasy ")
        scheduler.advanceUntilIdle()

        assertThat(presenter.filterState.value.searchText).isEqualTo(" final fantasy ")
        assertThat(presenter.filterState.value.filters.searchTerm).isEqualTo("final fantasy")
        assertThat(lastQuery().filters.searchTerm).isEqualTo("final fantasy")
    }

    @Test
    fun `a keystroke that does not change the trimmed term sends no request`() {
        val presenter = platformPresenter()
        presenter.onSearchTextChanged("zelda")
        scheduler.advanceUntilIdle()
        val requestsAfterSearch = repo.romQueries.size

        presenter.onSearchTextChanged("zelda ")
        scheduler.advanceUntilIdle()

        assertThat(repo.romQueries).hasSize(requestsAfterSearch)
        assertThat(presenter.filterState.value.searchText).isEqualTo("zelda ")
    }

    @Test
    fun `clearing the search box brings the whole platform back at once`() {
        val presenter = platformPresenter()
        presenter.onSearchTextChanged("zelda")
        scheduler.advanceUntilIdle()

        presenter.onSearchTextChanged("")
        scheduler.runCurrent() // no debounce wait

        assertThat(lastQuery()).isEqualTo(RomQuery.ByPlatform(7))
    }

    @Test
    fun `submitSearch applies the text immediately and the pending debounce does not fire again`() {
        val presenter = platformPresenter()

        presenter.onSearchTextChanged("metroid")
        presenter.submitSearch()
        scheduler.runCurrent()
        assertThat(lastQuery().filters.searchTerm).isEqualTo("metroid")
        val requestsAfterSubmit = repo.romQueries.size

        scheduler.advanceUntilIdle()
        assertThat(repo.romQueries).hasSize(requestsAfterSubmit)
    }

    @Test
    fun `applyFilters keeps the search term, which belongs to the search box`() {
        val presenter = platformPresenter()
        presenter.onSearchTextChanged("mega")
        scheduler.advanceUntilIdle()

        presenter.applyFilters(
            RomFilters(searchTerm = "ignored", genres = setOf("Platform"), releaseYearMin = 1990),
        )
        scheduler.runCurrent()

        val filters = lastQuery().filters
        assertThat(filters.searchTerm).isEqualTo("mega")
        assertThat(filters.genres).containsExactly("Platform")
        assertThat(filters.releaseYearMin).isEqualTo(1990)
        assertThat(presenter.filterState.value.filters).isEqualTo(filters)
    }

    @Test
    fun `applying the filters that are already active does not reload the grid`() {
        val presenter = platformPresenter()
        presenter.applyFilters(RomFilters(genres = setOf("Puzzle")))
        scheduler.runCurrent()
        val requests = repo.romQueries.size

        presenter.applyFilters(RomFilters(genres = setOf("Puzzle")))
        scheduler.runCurrent()

        assertThat(repo.romQueries).hasSize(requests)
    }

    @Test
    fun `setSort changes only the sort order`() {
        val presenter = platformPresenter()
        presenter.applyFilters(RomFilters(genres = setOf("Puzzle")))
        scheduler.runCurrent()

        presenter.setSort(RomSortOrder.RELEASE_NEWEST)
        scheduler.runCurrent()

        assertThat(lastQuery().filters).isEqualTo(
            RomFilters(genres = setOf("Puzzle"), sort = RomSortOrder.RELEASE_NEWEST),
        )
    }

    @Test
    fun `loadMore pages with the applied filters and continues from the filtered offset`() {
        val presenter = platformPresenter()
        presenter.applyFilters(RomFilters(genres = setOf("Platform")))
        scheduler.runCurrent()

        presenter.loadMore()
        scheduler.runCurrent()

        val (query, offset) = repo.romQueries.last()
        assertThat((query as RomQuery.ByPlatform).filters.genres).containsExactly("Platform")
        assertThat(offset).isEqualTo(40)
    }

    @Test
    fun `loadMore during a pending keystroke still pages the list that is on screen`() {
        val presenter = platformPresenter()
        presenter.onSearchTextChanged("sonic")
        scheduler.advanceUntilIdle()

        // The user has typed more, but the debounce has not applied it yet.
        presenter.onSearchTextChanged("sonic 3")
        presenter.loadMore()
        scheduler.runCurrent()

        val (query, offset) = repo.romQueries.last()
        assertThat((query as RomQuery.ByPlatform).filters.searchTerm).isEqualTo("sonic")
        assertThat(offset).isEqualTo(40)
    }

    @Test
    fun `a new search replaces the list instead of appending to the old one`() {
        val presenter = platformPresenter()
        presenter.loadMore()
        scheduler.runCurrent()
        assertThat((presenter.uiState.value.section as SectionState.Loaded).data).hasSize(80)

        repo.total = 3
        presenter.onSearchTextChanged("kirby")
        scheduler.advanceUntilIdle()

        val state = presenter.uiState.value
        assertThat((state.section as SectionState.Loaded).data).hasSize(3)
        assertThat(state.total).isEqualTo(3)
        assertThat(repo.romQueries.last().second).isEqualTo(0)
    }

    @Test
    fun `resetSearchAndFilters clears the box, the sort and every filter with one reload`() {
        val presenter = platformPresenter()
        presenter.onSearchTextChanged("contra")
        scheduler.advanceUntilIdle()
        presenter.applyFilters(RomFilters(genres = setOf("Shooter"), sort = RomSortOrder.RATING_HIGHEST))
        scheduler.runCurrent()
        val requests = repo.romQueries.size

        presenter.resetSearchAndFilters()
        scheduler.advanceUntilIdle()

        assertThat(presenter.filterState.value.searchText).isEmpty()
        assertThat(presenter.filterState.value.filters).isEqualTo(RomFilters())
        assertThat(repo.romQueries).hasSize(requests + 1)
        assertThat(lastQuery()).isEqualTo(RomQuery.ByPlatform(7))
    }

    @Test
    fun `resetSearchAndFilters cancels text that was typed but not applied yet`() {
        val presenter = platformPresenter()

        presenter.onSearchTextChanged("cont")
        presenter.resetSearchAndFilters()
        scheduler.advanceUntilIdle()

        assertThat(presenter.filterState.value.searchText).isEmpty()
        assertThat(repo.romQueries).hasSize(1) // nothing was ever applied, so nothing reloads
    }

    @Test
    fun `filter choices load on request, once, for this platform`() {
        val presenter = platformPresenter(platformId = 12)
        assertThat(presenter.filterState.value.options).isNull()
        assertThat(repo.filterOptionRequests).isEmpty() // browsing alone costs no extra request

        presenter.loadFilterOptions()
        assertThat(presenter.filterState.value.options).isEqualTo(SectionState.Loading)
        scheduler.runCurrent()
        presenter.loadFilterOptions() // reopening the dialog reuses the loaded choices
        scheduler.runCurrent()

        assertThat(repo.filterOptionRequests).containsExactly(12L)
        val options = presenter.filterState.value.options as SectionState.Loaded
        assertThat(options.data.genres).containsExactly("Platform", "Puzzle")
    }

    @Test
    fun `a failed filter choices load is reported and can be retried`() {
        val presenter = platformPresenter()
        repo.filterOptionsResult = LibraryResult.Failure(RommApiError.NETWORK_ERROR)

        presenter.loadFilterOptions()
        scheduler.runCurrent()
        assertThat(presenter.filterState.value.options).isEqualTo(SectionState.Error(RommApiError.NETWORK_ERROR))

        repo.filterOptionsResult = LibraryResult.Success(RomFilterOptions(genres = listOf("Racing")))
        presenter.loadFilterOptions() // an error is not cached, so reopening tries again
        scheduler.runCurrent()

        assertThat(repo.filterOptionRequests).hasSize(2)
        assertThat(presenter.filterState.value.options).isInstanceOf(SectionState.Loaded::class.java)
    }

    @Test
    fun `loading filter choices does not disturb text being typed`() {
        val presenter = platformPresenter()

        presenter.loadFilterOptions()
        presenter.onSearchTextChanged("ear")
        scheduler.runCurrent() // choices arrive while the debounce is still pending

        assertThat(presenter.filterState.value.searchText).isEqualTo("ear")
        assertThat(presenter.filterState.value.options).isInstanceOf(SectionState.Loaded::class.java)
    }

    @Test
    fun `collection grids do not offer filters and ignore filter calls`() {
        val presenter = RomGridPresenter(
            scope = scope,
            repository = repo,
            query = RomQuery.ByCollection(3),
            hideUnsupportedSystems = { false },
        )
        scheduler.runCurrent()

        presenter.onSearchTextChanged("mario")
        presenter.applyFilters(RomFilters(genres = setOf("Platform")))
        presenter.setSort(RomSortOrder.NAME_DESC)
        presenter.resetSearchAndFilters()
        presenter.loadFilterOptions()
        scheduler.advanceUntilIdle()

        assertThat(presenter.supportsFilters).isFalse()
        assertThat(repo.romQueries).containsExactly(RomQuery.ByCollection(3) to 0)
        assertThat(repo.filterOptionRequests).isEmpty()
        assertThat(presenter.filterState.value).isEqualTo(RomGridFilterUiState())
    }
}
