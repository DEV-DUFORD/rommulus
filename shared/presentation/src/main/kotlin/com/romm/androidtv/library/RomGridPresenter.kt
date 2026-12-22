package com.romm.androidtv.library

import com.romm.androidtv.emulation.model.ANDROID_CORE_ABIS
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.flow.Flow
import kotlinx.coroutines.flow.MutableStateFlow
import kotlinx.coroutines.flow.StateFlow
import kotlinx.coroutines.flow.asStateFlow
import kotlinx.coroutines.flow.distinctUntilChanged
import kotlinx.coroutines.flow.drop
import kotlinx.coroutines.flow.update
import kotlinx.coroutines.launch

private const val PAGE_SIZE = 40
/** Pause after the last keystroke before a platform search is sent, matching [SearchPresenter]. */
private const val SEARCH_DEBOUNCE_MS = 300L

/**
 * Generic paginated ROM grid, parameterized by a [RomQuery] (platform or
 * collection filter). Loads a first page on init; [loadMore] appends the
 * next page once the grid nears its end. A platform/collection can have
 * hundreds of ROMs (e.g. 343 confirmed live for one platform), so a single
 * fixed-size page is not sufficient.
 *
 * **Latest-refresh-wins semantics**: [generation] is incremented on every
 * [refresh]. Both [refresh] and [loadMore] capture the generation at launch
 * time and check it before writing to [_uiState]. A non-cooperative repository
 * that returns stale data after cancellation cannot overwrite newer state.
 * loadMore belongs to its captured generation and cannot append after refresh.
 * isLoadingMore is only cleared when the capturing generation still matches,
 * preventing an old job's finally block from corrupting a newer state's flag.
 *
 * **Search, sort and filters** are offered for platform grids only
 * ([supportsFilters]). The search box text and the applied [RomFilters] live in
 * [filterState]; every change to the applied filters goes through [refresh], so it
 * inherits the same latest-refresh-wins guarantees, and [loadMore] always pages with
 * the query its grid was loaded with ([activeQuery]).
 *
 * Platform-neutral: all async work runs in the injected [scope] so the whole
 * presenter is exercisable by plain JVM unit tests (Linux port Phase 4).
 */
class RomGridPresenter(
    private val scope: CoroutineScope,
    private val repository: LibraryRepository,
    private val query: RomQuery,
    private val hideUnsupportedSystems: () -> Boolean = { true },
    private val supportedCoreAbis: Set<String> = ANDROID_CORE_ABIS,
    hideUnsupportedSystemsFlow: Flow<Boolean>? = null,
    refreshEvents: Flow<Unit>? = null,
    private val extraSupportedSlugs: () -> Set<String> = { emptySet() },
    extraSupportedSlugsFlow: Flow<Set<String>>? = null,
) {

    private val _uiState = MutableStateFlow(RomGridUiState())
    val uiState: StateFlow<RomGridUiState> = _uiState.asStateFlow()

    /** Monotonically increasing token; bumped on every new refresh so that stale
     * in-flight responses for an older generation are discarded. */
    @Volatile private var generation: Int = 0

    /** Tracks the current refresh so it can be cancelled when a new refresh begins. */
    private var refreshJob: Job? = null
    /** Tracks an in-flight loadMore so it can be cancelled by a subsequent refresh. */
    private var loadMoreJob: Job? = null

    /** Non-null only for platform grids, the one grid kind that offers search, sort and filters. */
    private val platformQuery: RomQuery.ByPlatform? = query as? RomQuery.ByPlatform

    /** Whether this grid offers the search box, sort order and filters. */
    val supportsFilters: Boolean = platformQuery != null

    private val _filterState = MutableStateFlow(
        RomGridFilterUiState(
            searchText = platformQuery?.filters?.searchTerm.orEmpty(),
            filters = platformQuery?.filters ?: RomFilters(),
        ),
    )
    val filterState: StateFlow<RomGridFilterUiState> = _filterState.asStateFlow()

    /** The query the grid currently shows; set by [refresh] and reused by [loadMore]. */
    private var activeQuery: RomQuery = query

    private var searchDebounceJob: Job? = null
    private var filterOptionsJob: Job? = null

    init {
        refresh()
        // React to preference changes from Settings: re-fetch the grid when the
        // hide-unsupported-systems toggle flips. The initial emission is dropped
        // because we already called refresh() above with the current value.
        hideUnsupportedSystemsFlow?.let { flow ->
            scope.launch {
                flow.drop(1).collect { refresh() }
            }
        }
        extraSupportedSlugsFlow?.let { flow ->
            scope.launch {
                flow.distinctUntilChanged().drop(1).collect { refresh() }
            }
        }
        refreshEvents?.let { events ->
            scope.launch {
                events.collect { refresh() }
            }
        }
    }

    fun refresh() {
        // Cancel any in-flight refresh and loadMore so stale responses cannot overwrite newer state.
        refreshJob?.cancel()
        loadMoreJob?.cancel()
        generation++
        val capturedGeneration = generation
        val requestQuery = platformQuery?.copy(filters = _filterState.value.filters) ?: query
        activeQuery = requestQuery
        _uiState.value = RomGridUiState()
        refreshJob = scope.launch {
            val hideFlag = hideUnsupportedSystems()
            val extraSlugs = extraSupportedSlugs()
            val state = when (val result = repository.fetchRomsPage(requestQuery, PAGE_SIZE, offset = 0)) {
                is LibraryResult.Success -> RomGridUiState(
                    section = SectionState.Loaded(
                        result.data.roms.filterUnsupportedIfHidden(hideFlag, supportedCoreAbis, extraSlugs),
                    ),
                    total = result.data.total,
                    rawFetchedCount = result.data.roms.size,
                )
                is LibraryResult.Failure -> RomGridUiState(section = SectionState.Error(result.error))
            }
            // Only write if no newer refresh has begun since we started fetching.
            if (generation == capturedGeneration) {
                _uiState.value = state
            }
        }
    }

    /**
     * Fetches the next page and appends it, unless already loaded in full or a load is already
     * in flight. The next page's `offset` is [RomGridUiState.rawFetchedCount] (raw server count),
     * not `loadedRoms.size` — the appended result is de-duplicated by [LibraryRom.id] below since
     * `group_by_meta_id` can shift which sibling rom represents a group across a page boundary,
     * occasionally returning the same id on two consecutive pages. Without the de-dup, the grid's
     * `items(..., key = { it.id })` would crash with a duplicate-key exception the moment the
     * overlapping page renders (i.e. right when the user scrolls near the end of a collection).
     */
    fun loadMore() {
        val current = _uiState.value
        val loadedRoms = (current.section as? SectionState.Loaded)?.data ?: return
        if (current.isLoadingMore || current.rawFetchedCount >= current.total) return

        // Cancel any stale loadMore from a prior cycle.
        loadMoreJob?.cancel()

        // Capture the generation at call time so a stale response from an older
        // generation is dropped when a newer refresh occurs mid-pagination.
        val capturedGeneration = generation
        // Page with the query this grid was loaded with, so a search or filter change that
        // has not been applied yet can never mix its results into the current list.
        val requestQuery = activeQuery

        _uiState.value = current.copy(isLoadingMore = true)
        loadMoreJob = scope.launch {
            val hideFlag = hideUnsupportedSystems()
            val extraSlugs = extraSupportedSlugs()
            when (val result = repository.fetchRomsPage(requestQuery, PAGE_SIZE, offset = current.rawFetchedCount)) {
                is LibraryResult.Success -> {
                    // Only append if no newer refresh has begun since we started.
                    if (generation == capturedGeneration) {
                        val merged = (
                            loadedRoms +
                                result.data.roms.filterUnsupportedIfHidden(hideFlag, supportedCoreAbis, extraSlugs)
                            )
                            .distinctBy { it.id }
                        _uiState.value = _uiState.value.copy(
                            section = SectionState.Loaded(merged),
                            total = result.data.total,
                            rawFetchedCount = current.rawFetchedCount + result.data.roms.size,
                            isLoadingMore = false,
                        )
                    }
                    // Else: a newer refresh owns the UI state; do not touch it.
                }
                is LibraryResult.Failure -> {
                    // Only clear isLoadingMore if we're still the current generation;
                    // a newer refresh may have set its own loading state.
                    if (generation == capturedGeneration) {
                        _uiState.value = _uiState.value.copy(isLoadingMore = false)
                    }
                }
            }
        }
    }

    /**
     * Updates the search box text (from the field's `onValueChange`). The text is kept
     * exactly as typed; the trimmed term is applied after [SEARCH_DEBOUNCE_MS] ms without
     * another keystroke. Clearing the box applies at once so the full platform comes
     * straight back.
     */
    fun onSearchTextChanged(text: String) {
        if (!supportsFilters) return
        _filterState.update { it.copy(searchText = text) }
        searchDebounceJob?.cancel()
        searchDebounceJob = null

        val term = text.trim()
        if (term == _filterState.value.filters.searchTerm) return
        if (term.isEmpty()) {
            applySearchTerm(term)
        } else {
            searchDebounceJob = scope.launch {
                delay(SEARCH_DEBOUNCE_MS)
                applySearchTerm(term)
            }
        }
    }

    /** Applies the current search box text now (keyboard Search action), skipping the debounce. */
    fun submitSearch() {
        if (!supportsFilters) return
        searchDebounceJob?.cancel()
        searchDebounceJob = null
        applySearchTerm(_filterState.value.searchText.trim())
    }

    private fun applySearchTerm(term: String) {
        if (term == _filterState.value.filters.searchTerm) return
        _filterState.update { it.copy(filters = it.filters.copy(searchTerm = term)) }
        refresh()
    }

    /**
     * Applies the sort order and filters chosen in the sort and filter dialogs. The search
     * term belongs to the search box, so the one in [filters] is ignored and the applied
     * term is kept.
     */
    fun applyFilters(filters: RomFilters) {
        if (!supportsFilters) return
        val current = _filterState.value.filters
        val next = filters.copy(searchTerm = current.searchTerm)
        if (next == current) return
        _filterState.update { it.copy(filters = next) }
        refresh()
    }

    /** Changes only the sort order, keeping the search term and filters. */
    fun setSort(sort: RomSortOrder) {
        applyFilters(_filterState.value.filters.copy(sort = sort))
    }

    /** Clears the search box, the sort order and every filter, returning to the full platform. */
    fun resetSearchAndFilters() {
        if (!supportsFilters) return
        searchDebounceJob?.cancel()
        searchDebounceJob = null
        val current = _filterState.value
        if (current.searchText.isEmpty() && current.filters == RomFilters()) return
        val filtersChanged = current.filters != RomFilters()
        _filterState.update { it.copy(searchText = "", filters = RomFilters()) }
        if (filtersChanged) refresh()
    }

    /**
     * Loads the platform's filter choices for the filter dialog. Called when the dialog
     * opens instead of with the grid, so browsing a platform costs no extra request.
     * A finished or in-flight load is reused unless [force] is set (the dialog's Retry).
     */
    fun loadFilterOptions(force: Boolean = false) {
        val platform = platformQuery ?: return
        val existing = _filterState.value.options
        if (!force && (existing is SectionState.Loading || existing is SectionState.Loaded)) return

        filterOptionsJob?.cancel()
        _filterState.update { it.copy(options = SectionState.Loading) }
        filterOptionsJob = scope.launch {
            val loaded: SectionState<RomFilterOptions> =
                when (val result = repository.fetchFilterOptions(platform.platformId)) {
                    is LibraryResult.Success -> SectionState.Loaded(result.data)
                    is LibraryResult.Failure -> SectionState.Error(result.error)
                }
            _filterState.update { it.copy(options = loaded) }
        }
    }
}
