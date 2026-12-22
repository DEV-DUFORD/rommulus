package com.romm.androidtv.library.ui

import androidx.activity.compose.BackHandler
import androidx.compose.foundation.BorderStroke
import androidx.compose.foundation.ExperimentalFoundationApi
import androidx.compose.foundation.LocalIndication
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsFocusedAsState
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.RowScope
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.lazy.LazyColumn
import androidx.compose.foundation.lazy.LazyListScope
import androidx.compose.foundation.lazy.items
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.selection.selectable
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.material.icons.Icons
import androidx.compose.material.icons.automirrored.filled.Sort
import androidx.compose.material.icons.filled.CheckBox
import androidx.compose.material.icons.filled.CheckBoxOutlineBlank
import androidx.compose.material.icons.filled.Close
import androidx.compose.material.icons.filled.ExpandLess
import androidx.compose.material.icons.filled.ExpandMore
import androidx.compose.material.icons.filled.FilterList
import androidx.compose.material.icons.filled.RadioButtonChecked
import androidx.compose.material.icons.filled.RadioButtonUnchecked
import androidx.compose.material.icons.filled.Search
import androidx.compose.material3.CircularProgressIndicator
import androidx.compose.material3.Icon
import androidx.compose.material3.MaterialTheme
import androidx.compose.material3.Text
import androidx.compose.material3.TextButton
import androidx.compose.material3.TextFieldColors
import androidx.compose.material3.TextFieldDefaults
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.vector.ImageVector
import androidx.compose.ui.platform.testTag
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.input.KeyboardType
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.window.Dialog
import androidx.compose.ui.window.DialogProperties
import com.romm.androidtv.library.RomFilterOptions
import com.romm.androidtv.library.RomFilters
import com.romm.androidtv.library.RomSortOrder
import com.romm.androidtv.library.SectionState

/**
 * Search box, sort order and filters for a platform's game grid ([RomGridScreen]).
 *
 * Everything here is plain state-in/events-out UI; the search debounce, the applied
 * [RomFilters] and the filter choices live in `RomGridPresenter`. Every control is a
 * focusable row or pill with a visible focus state, so the same layout works with touch,
 * a D-pad remote and a gamepad.
 */

/** Sections with more choices than this get a text box to narrow the list (developers run to hundreds). */
private const val NARROW_FIELD_THRESHOLD = 12

/** Release years outside this range are treated as a typo and ignored. */
private val RELEASE_YEAR_RANGE = 1950..2100

/** Choices for the minimum rating filter, on RomM's 0 to 100 scale; null means any rating. */
private val MIN_RATING_CHOICES: List<Int?> = listOf(null, 60, 70, 80, 90)

internal fun RomSortOrder.label(): String = when (this) {
    RomSortOrder.NAME_ASC -> "Name, A to Z"
    RomSortOrder.NAME_DESC -> "Name, Z to A"
    RomSortOrder.RELEASE_NEWEST -> "Release date, newest first"
    RomSortOrder.RELEASE_OLDEST -> "Release date, oldest first"
    RomSortOrder.RATING_HIGHEST -> "Rating, highest first"
    RomSortOrder.RECENTLY_ADDED -> "Recently added"
    RomSortOrder.RECENTLY_PLAYED -> "Recently played"
}

/** Compact form of [label] for the sort pill, which shares one row with the filter pills. */
internal fun RomSortOrder.shortLabel(): String = when (this) {
    RomSortOrder.NAME_ASC -> "Name A to Z"
    RomSortOrder.NAME_DESC -> "Name Z to A"
    RomSortOrder.RELEASE_NEWEST -> "Newest"
    RomSortOrder.RELEASE_OLDEST -> "Oldest"
    RomSortOrder.RATING_HIGHEST -> "Top rated"
    RomSortOrder.RECENTLY_ADDED -> "Recently added"
    RomSortOrder.RECENTLY_PLAYED -> "Recently played"
}

/**
 * Reads the two release year boxes into an inclusive (from, to) pair. Blank or
 * out-of-range entries count as "not set", and a reversed pair is swapped rather than
 * producing a range that can never match.
 */
internal fun parseReleaseYearRange(fromText: String, toText: String): Pair<Int?, Int?> {
    val first = fromText.trim().toIntOrNull()?.takeIf { it in RELEASE_YEAR_RANGE }
    val second = toText.trim().toIntOrNull()?.takeIf { it in RELEASE_YEAR_RANGE }
    return if (first != null && second != null && first > second) Pair(second, first) else Pair(first, second)
}

internal fun releaseYearSummary(from: Int?, to: Int?): String = when {
    from != null && to != null && from == to -> "$from"
    from != null && to != null -> "$from to $to"
    from != null -> "$from or later"
    to != null -> "$to or earlier"
    else -> "Any"
}

private fun selectionSummary(selected: Set<String>): String = when (selected.size) {
    0 -> "Any"
    1 -> selected.first()
    else -> "${selected.size} selected"
}

@Composable
private fun filterFieldColors(): TextFieldColors = TextFieldDefaults.colors(
    focusedContainerColor = RommTvColors.NightLo,
    unfocusedContainerColor = RommTvColors.NightLo,
    focusedIndicatorColor = RommTvColors.Romm500,
    unfocusedIndicatorColor = RommTvColors.TextSecondary.copy(alpha = 0.3f),
)

/**
 * One applied filter, as shown in the row of chips under the search box. [remove] returns
 * the filters with just this one switched off, so tapping a chip undoes exactly what its
 * label says.
 */
internal data class ActiveFilterChip(val label: String, val remove: (RomFilters) -> RomFilters)

/**
 * Every filter currently applied, in the same order as the filter dialog's sections. A
 * multi-value filter gets one chip per value so each can be removed on its own. The search
 * term and sort order are not listed: the search box and the sort pill already show them.
 */
internal fun activeFilterChips(filters: RomFilters): List<ActiveFilterChip> = buildList {
    filters.genres.forEach { value ->
        add(ActiveFilterChip("Genre: $value") { it.copy(genres = it.genres - value) })
    }
    if (filters.releaseYearMin != null || filters.releaseYearMax != null) {
        add(
            ActiveFilterChip("Released: ${releaseYearSummary(filters.releaseYearMin, filters.releaseYearMax)}") {
                it.copy(releaseYearMin = null, releaseYearMax = null)
            },
        )
    }
    filters.minRating?.let { rating ->
        add(ActiveFilterChip("Rating: $rating or higher") { it.copy(minRating = null) })
    }
    filters.developers.forEach { value ->
        add(ActiveFilterChip("Developer: $value") { it.copy(developers = it.developers - value) })
    }
    filters.publishers.forEach { value ->
        add(ActiveFilterChip("Publisher: $value") { it.copy(publishers = it.publishers - value) })
    }
    filters.franchises.forEach { value ->
        add(ActiveFilterChip("Franchise: $value") { it.copy(franchises = it.franchises - value) })
    }
    filters.playerCounts.forEach { value ->
        add(ActiveFilterChip("Players: $value") { it.copy(playerCounts = it.playerCounts - value) })
    }
    filters.gameModes.forEach { value ->
        add(ActiveFilterChip("Game mode: $value") { it.copy(gameModes = it.gameModes - value) })
    }
    filters.ageRatings.forEach { value ->
        add(ActiveFilterChip("Age rating: $value") { it.copy(ageRatings = it.ageRatings - value) })
    }
    filters.regions.forEach { value ->
        add(ActiveFilterChip("Region: $value") { it.copy(regions = it.regions - value) })
    }
    filters.languages.forEach { value ->
        add(ActiveFilterChip("Language: $value") { it.copy(languages = it.languages - value) })
    }
    if (filters.favoritesOnly) {
        add(ActiveFilterChip("Favorites only") { it.copy(favoritesOnly = false) })
    }
    if (filters.achievementsOnly) {
        add(ActiveFilterChip("Has RetroAchievements") { it.copy(achievementsOnly = false) })
    }
}

/**
 * The applied filters, spelled out as removable chips so it is always visible what the
 * grid is narrowed to. Emits nothing when no filter is applied. Tapping a chip removes
 * that one filter.
 */
@Composable
internal fun ActiveFilterChipsRow(
    filters: RomFilters,
    onFiltersChanged: (RomFilters) -> Unit,
    modifier: Modifier = Modifier,
) {
    val chips = activeFilterChips(filters)
    if (chips.isEmpty()) return
    Row(
        modifier = modifier
            .fillMaxWidth()
            .horizontalScroll(rememberScrollState())
            .testTag("rom_grid_active_filters"),
        horizontalArrangement = Arrangement.spacedBy(8.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        Text(
            text = "Showing only:",
            style = MaterialTheme.typography.labelLarge,
            color = RommTvColors.TextSecondary,
            maxLines = 1,
        )
        chips.forEach { chip ->
            FilterPill(
                label = chip.label,
                icon = Icons.Filled.Close,
                highlighted = true,
                contentDescription = "Remove filter ${chip.label}",
                testTag = "rom_grid_active_filter",
                iconAfterLabel = true,
                onClick = { onFiltersChanged(chip.remove(filters)) },
            )
        }
    }
}

/**
 * The search box plus Sort, Filters and Reset pills shown between a platform's title and
 * its grid. [compact] stacks the pills under the search box (portrait phones); otherwise
 * they share one row with it.
 */
@Composable
internal fun RomGridFilterBar(
    title: String,
    searchText: String,
    filters: RomFilters,
    compact: Boolean,
    touchEditEnabled: Boolean,
    onSearchTextChanged: (String) -> Unit,
    onSubmitSearch: () -> Unit,
    onOpenSort: () -> Unit,
    onOpenFilters: () -> Unit,
    onReset: () -> Unit,
    modifier: Modifier = Modifier,
) {
    val showReset = searchText.isNotEmpty() || filters.isActive
    if (compact) {
        Column(modifier = modifier.fillMaxWidth()) {
            RomGridSearchField(
                title = title,
                searchText = searchText,
                touchEditEnabled = touchEditEnabled,
                onSearchTextChanged = onSearchTextChanged,
                onSubmitSearch = onSubmitSearch,
                modifier = Modifier.fillMaxWidth(),
            )
            Spacer(modifier = Modifier.height(8.dp))
            Row(
                modifier = Modifier.fillMaxWidth().horizontalScroll(rememberScrollState()),
                horizontalArrangement = Arrangement.spacedBy(8.dp),
                verticalAlignment = Alignment.CenterVertically,
            ) {
                RomGridFilterPills(filters, showReset, onOpenSort, onOpenFilters, onReset)
            }
        }
    } else {
        Row(
            modifier = modifier.fillMaxWidth(),
            horizontalArrangement = Arrangement.spacedBy(8.dp),
            verticalAlignment = Alignment.CenterVertically,
        ) {
            RomGridSearchField(
                title = title,
                searchText = searchText,
                touchEditEnabled = touchEditEnabled,
                onSearchTextChanged = onSearchTextChanged,
                onSubmitSearch = onSubmitSearch,
                modifier = Modifier.weight(1f),
            )
            RomGridFilterPills(filters, showReset, onOpenSort, onOpenFilters, onReset)
        }
    }
}

@Composable
private fun RomGridSearchField(
    title: String,
    searchText: String,
    touchEditEnabled: Boolean,
    onSearchTextChanged: (String) -> Unit,
    onSubmitSearch: () -> Unit,
    modifier: Modifier = Modifier,
) {
    ControllerFriendlyTextField(
        value = searchText,
        onValueChange = onSearchTextChanged,
        placeholder = {
            Text(
                text = "Search in $title",
                color = RommTvColors.TextSecondary,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
            )
        },
        leadingIcon = {
            Icon(
                imageVector = Icons.Filled.Search,
                contentDescription = null,
                tint = RommTvColors.TextSecondary,
            )
        },
        touchEditEnabled = touchEditEnabled,
        singleLine = true,
        keyboardOptions = KeyboardOptions(imeAction = ImeAction.Search),
        keyboardActions = KeyboardActions(onSearch = { onSubmitSearch() }),
        modifier = modifier.testTag("rom_grid_search"),
        colors = filterFieldColors(),
    )
}

@Composable
private fun RomGridFilterPills(
    filters: RomFilters,
    showReset: Boolean,
    onOpenSort: () -> Unit,
    onOpenFilters: () -> Unit,
    onReset: () -> Unit,
) {
    val filterCount = filters.activeFilterCount
    FilterPill(
        label = filters.sort.shortLabel(),
        icon = Icons.AutoMirrored.Filled.Sort,
        highlighted = filters.sort != RomSortOrder.NAME_ASC,
        contentDescription = "Sort by ${filters.sort.label()}",
        testTag = "rom_grid_sort",
        onClick = onOpenSort,
    )
    FilterPill(
        label = if (filterCount > 0) "Filters ($filterCount)" else "Filters",
        icon = Icons.Filled.FilterList,
        highlighted = filterCount > 0,
        contentDescription = null,
        testTag = "rom_grid_filters",
        onClick = onOpenFilters,
    )
    if (showReset) {
        FilterPill(
            label = "Reset",
            icon = Icons.Filled.Close,
            highlighted = false,
            contentDescription = "Reset search, sort and filters",
            testTag = "rom_grid_reset",
            onClick = onReset,
        )
    }
}

@Composable
private fun FilterPill(
    label: String,
    icon: ImageVector,
    highlighted: Boolean,
    contentDescription: String?,
    testTag: String,
    iconAfterLabel: Boolean = false,
    onClick: () -> Unit,
) {
    val interactionSource = remember { MutableInteractionSource() }
    val isFocused by interactionSource.collectIsFocusedAsState()
    val shape = RoundedCornerShape(20.dp)
    Row(
        modifier = Modifier
            .testTag(testTag)
            .height(40.dp)
            .clip(shape)
            .background(
                color = when {
                    isFocused -> RommTvColors.Romm600.copy(alpha = 0.35f)
                    highlighted -> RommTvColors.Romm600.copy(alpha = 0.2f)
                    else -> RommTvColors.NightLo
                },
                shape = shape,
            )
            .border(
                border = BorderStroke(
                    width = if (isFocused) 2.dp else 1.dp,
                    color = if (isFocused || highlighted) RommTvColors.Romm500 else RommTvColors.TextSecondary.copy(alpha = 0.2f),
                ),
                shape = shape,
            )
            .clickable(
                interactionSource = interactionSource,
                indication = LocalIndication.current,
                role = Role.Button,
                onClickLabel = contentDescription,
                onClick = onClick,
            )
            .padding(horizontal = 14.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        val contentColor = if (isFocused) Color.White else RommTvColors.TextPrimary
        if (!iconAfterLabel) {
            Icon(imageVector = icon, contentDescription = null, tint = contentColor, modifier = Modifier.size(18.dp))
            Spacer(modifier = Modifier.width(6.dp))
        }
        Text(
            text = label,
            style = MaterialTheme.typography.labelLarge,
            color = contentColor,
            maxLines = 1,
        )
        if (iconAfterLabel) {
            Spacer(modifier = Modifier.width(6.dp))
            Icon(imageVector = icon, contentDescription = null, tint = contentColor, modifier = Modifier.size(18.dp))
        }
    }
}

/** Single-choice list of sort orders. Picking one applies it and closes the dialog. */
@Composable
internal fun RomSortDialog(
    current: RomSortOrder,
    onSelect: (RomSortOrder) -> Unit,
    onDismiss: () -> Unit,
) {
    Dialog(
        onDismissRequest = onDismiss,
        properties = DialogProperties(dismissOnBackPress = false, dismissOnClickOutside = true),
    ) {
        // Registered inside the Dialog so it binds to the Dialog window's own back
        // dispatcher (see GameDetailErrorAlert).
        BackHandler { onDismiss() }
        Column(
            modifier = Modifier
                .widthIn(min = 280.dp, max = 420.dp)
                .clip(RoundedCornerShape(12.dp))
                .background(RommTvColors.NightHi)
                .padding(12.dp)
                .verticalScroll(rememberScrollState()),
        ) {
            Text(
                text = "Sort by",
                style = MaterialTheme.typography.titleLarge,
                color = RommTvColors.TextPrimary,
                modifier = Modifier.padding(start = 12.dp, top = 8.dp, bottom = 8.dp),
            )
            RomSortOrder.values().forEach { order ->
                ChoiceRow(
                    label = order.label(),
                    selected = order == current,
                    radio = true,
                    onClick = { onSelect(order) },
                )
            }
        }
    }
}

/**
 * Full-screen filter editor. Choices are edited on a private draft and sent to [onApply]
 * once, when the user leaves, so picking five genres costs one request instead of five.
 *
 * Leaving keeps the choices: the "Save and return" button at the top right, the back
 * arrow and the system Back button all apply the draft. Ticking a box and backing out is
 * the natural gesture, and silently dropping the ticks made the filter look broken. Only
 * the explicit Cancel button discards.
 *
 * The year, rating and toggle filters work without [options]; the list-based sections
 * appear once the platform's choices have loaded.
 */
@Composable
internal fun RomFilterDialog(
    title: String,
    initial: RomFilters,
    options: SectionState<RomFilterOptions>?,
    touchEditEnabled: Boolean,
    onRetryOptions: () -> Unit,
    onApply: (RomFilters) -> Unit,
    onDismiss: () -> Unit,
) {
    var draft by remember { mutableStateOf(initial) }
    var expandedSection by remember { mutableStateOf<String?>(null) }
    var narrowText by remember { mutableStateOf("") }
    var yearFromText by remember { mutableStateOf(initial.releaseYearMin?.toString().orEmpty()) }
    var yearToText by remember { mutableStateOf(initial.releaseYearMax?.toString().orEmpty()) }

    val choices = (options as? SectionState.Loaded)?.data ?: RomFilterOptions()
    val toggleSection: (String) -> Unit = { key ->
        expandedSection = if (expandedSection == key) null else key
        narrowText = ""
    }
    val (yearFrom, yearTo) = parseReleaseYearRange(yearFromText, yearToText)
    val saveAndReturn: () -> Unit = {
        onApply(draft.copy(releaseYearMin = yearFrom, releaseYearMax = yearTo))
    }

    Dialog(
        onDismissRequest = saveAndReturn,
        properties = DialogProperties(
            dismissOnBackPress = false,
            dismissOnClickOutside = false,
            usePlatformDefaultWidth = false,
        ),
    ) {
        BackHandler { saveAndReturn() }
        Box(
            modifier = Modifier
                .fillMaxSize()
                .clip(RoundedCornerShape(12.dp))
                .background(RommTvColors.NightHi)
                .safeDrawingPadding(),
        ) {
            Column(modifier = Modifier.fillMaxSize().padding(16.dp)) {
                Row(modifier = Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                    RomGridBackButton(
                        onClick = saveAndReturn,
                        testTag = "rom_filter_back",
                        description = "Save and return",
                    )
                    Spacer(modifier = Modifier.width(12.dp))
                    Column(modifier = Modifier.weight(1f)) {
                        Text(
                            text = "Filters",
                            style = MaterialTheme.typography.headlineSmall,
                            color = RommTvColors.TextPrimary,
                            maxLines = 1,
                        )
                        Text(
                            text = title,
                            style = MaterialTheme.typography.bodySmall,
                            color = RommTvColors.TextSecondary,
                            maxLines = 1,
                            overflow = TextOverflow.Ellipsis,
                        )
                    }
                    Spacer(modifier = Modifier.width(8.dp))
                    TvButton(onClick = saveAndReturn, modifier = Modifier.testTag("rom_filter_apply")) {
                        Text("Save and return", maxLines = 1)
                    }
                }
                Spacer(modifier = Modifier.height(8.dp))
                Text(
                    text = "Tick what you want, then Save and return. Games must match every filter you set.",
                    style = MaterialTheme.typography.bodySmall,
                    color = RommTvColors.TextSecondary,
                    modifier = Modifier.padding(horizontal = 12.dp),
                )
                Spacer(modifier = Modifier.height(12.dp))

                LazyColumn(modifier = Modifier.fillMaxWidth().weight(1f)) {
                    when (options) {
                        null, is SectionState.Loading -> item(key = "options:loading") {
                            Row(
                                modifier = Modifier.fillMaxWidth().padding(12.dp),
                                verticalAlignment = Alignment.CenterVertically,
                            ) {
                                CircularProgressIndicator(
                                    color = RommTvColors.Romm500,
                                    strokeWidth = 2.dp,
                                    modifier = Modifier.size(18.dp),
                                )
                                Spacer(modifier = Modifier.width(12.dp))
                                Text(
                                    text = "Loading the choices for this platform",
                                    style = MaterialTheme.typography.bodyMedium,
                                    color = RommTvColors.TextSecondary,
                                )
                            }
                        }
                        is SectionState.Error -> item(key = "options:error") {
                            Row(
                                modifier = Modifier.fillMaxWidth().padding(horizontal = 12.dp),
                                verticalAlignment = Alignment.CenterVertically,
                            ) {
                                Text(
                                    text = "Couldn't load the choices for this platform " +
                                        "(${options.error.name.lowercase().replace('_', ' ')})",
                                    style = MaterialTheme.typography.bodyMedium,
                                    color = RommTvColors.TextSecondary,
                                    modifier = Modifier.weight(1f),
                                )
                                TextButton(onClick = onRetryOptions, modifier = Modifier.tvButtonFocus()) {
                                    Text("Retry", color = RommTvColors.Romm300)
                                }
                            }
                        }
                        is SectionState.Loaded -> Unit
                    }

                    multiSelectSection(
                        key = "genres",
                        title = "Genre",
                        options = choices.genres,
                        selected = draft.genres,
                        expanded = expandedSection == "genres",
                        narrowText = narrowText,
                        touchEditEnabled = touchEditEnabled,
                        onToggleExpanded = { toggleSection("genres") },
                        onNarrowTextChanged = { narrowText = it },
                        onSelectionChanged = { draft = draft.copy(genres = it) },
                    )

                    item(key = "section:year") {
                        SectionHeader(
                            title = "Release year",
                            summary = releaseYearSummary(yearFrom, yearTo),
                            active = yearFrom != null || yearTo != null,
                            expanded = expandedSection == "year",
                            onClick = { toggleSection("year") },
                        )
                    }
                    if (expandedSection == "year") {
                        item(key = "year:fields") {
                            Column(modifier = Modifier.fillMaxWidth().padding(start = 24.dp, end = 12.dp, bottom = 8.dp)) {
                                Row(horizontalArrangement = Arrangement.spacedBy(12.dp)) {
                                    ControllerFriendlyTextField(
                                        value = yearFromText,
                                        onValueChange = { yearFromText = it.filter(Char::isDigit).take(4) },
                                        label = { Text("From") },
                                        touchEditEnabled = touchEditEnabled,
                                        singleLine = true,
                                        keyboardOptions = KeyboardOptions(
                                            keyboardType = KeyboardType.Number,
                                            imeAction = ImeAction.Done,
                                        ),
                                        modifier = Modifier.weight(1f).testTag("rom_filter_year_from"),
                                        colors = filterFieldColors(),
                                    )
                                    ControllerFriendlyTextField(
                                        value = yearToText,
                                        onValueChange = { yearToText = it.filter(Char::isDigit).take(4) },
                                        label = { Text("To") },
                                        touchEditEnabled = touchEditEnabled,
                                        singleLine = true,
                                        keyboardOptions = KeyboardOptions(
                                            keyboardType = KeyboardType.Number,
                                            imeAction = ImeAction.Done,
                                        ),
                                        modifier = Modifier.weight(1f).testTag("rom_filter_year_to"),
                                        colors = filterFieldColors(),
                                    )
                                }
                                Spacer(modifier = Modifier.height(6.dp))
                                Text(
                                    text = "Leave a box empty for no limit. Games with no release date are " +
                                        "hidden while a year is set.",
                                    style = MaterialTheme.typography.bodySmall,
                                    color = RommTvColors.TextSecondary,
                                )
                            }
                        }
                    }

                    item(key = "section:rating") {
                        SectionHeader(
                            title = "Minimum rating",
                            summary = draft.minRating?.let { "$it or higher" } ?: "Any",
                            active = draft.minRating != null,
                            expanded = expandedSection == "rating",
                            onClick = { toggleSection("rating") },
                        )
                    }
                    if (expandedSection == "rating") {
                        items(MIN_RATING_CHOICES, key = { "rating:${it ?: "any"}" }) { rating ->
                            ChoiceRow(
                                label = rating?.let { "$it or higher (out of 100)" } ?: "Any rating",
                                selected = draft.minRating == rating,
                                radio = true,
                                onClick = { draft = draft.copy(minRating = rating) },
                                modifier = Modifier.padding(start = 12.dp),
                            )
                        }
                    }

                    multiSelectSection(
                        key = "developers",
                        title = "Developer",
                        options = choices.developers,
                        selected = draft.developers,
                        expanded = expandedSection == "developers",
                        narrowText = narrowText,
                        touchEditEnabled = touchEditEnabled,
                        onToggleExpanded = { toggleSection("developers") },
                        onNarrowTextChanged = { narrowText = it },
                        onSelectionChanged = { draft = draft.copy(developers = it) },
                    )
                    multiSelectSection(
                        key = "publishers",
                        title = "Publisher",
                        options = choices.publishers,
                        selected = draft.publishers,
                        expanded = expandedSection == "publishers",
                        narrowText = narrowText,
                        touchEditEnabled = touchEditEnabled,
                        onToggleExpanded = { toggleSection("publishers") },
                        onNarrowTextChanged = { narrowText = it },
                        onSelectionChanged = { draft = draft.copy(publishers = it) },
                    )
                    multiSelectSection(
                        key = "franchises",
                        title = "Franchise",
                        options = choices.franchises,
                        selected = draft.franchises,
                        expanded = expandedSection == "franchises",
                        narrowText = narrowText,
                        touchEditEnabled = touchEditEnabled,
                        onToggleExpanded = { toggleSection("franchises") },
                        onNarrowTextChanged = { narrowText = it },
                        onSelectionChanged = { draft = draft.copy(franchises = it) },
                    )
                    multiSelectSection(
                        key = "playerCounts",
                        title = "Players",
                        options = choices.playerCounts,
                        selected = draft.playerCounts,
                        expanded = expandedSection == "playerCounts",
                        narrowText = narrowText,
                        touchEditEnabled = touchEditEnabled,
                        onToggleExpanded = { toggleSection("playerCounts") },
                        onNarrowTextChanged = { narrowText = it },
                        onSelectionChanged = { draft = draft.copy(playerCounts = it) },
                    )
                    multiSelectSection(
                        key = "gameModes",
                        title = "Game mode",
                        options = choices.gameModes,
                        selected = draft.gameModes,
                        expanded = expandedSection == "gameModes",
                        narrowText = narrowText,
                        touchEditEnabled = touchEditEnabled,
                        onToggleExpanded = { toggleSection("gameModes") },
                        onNarrowTextChanged = { narrowText = it },
                        onSelectionChanged = { draft = draft.copy(gameModes = it) },
                    )
                    multiSelectSection(
                        key = "ageRatings",
                        title = "Age rating",
                        options = choices.ageRatings,
                        selected = draft.ageRatings,
                        expanded = expandedSection == "ageRatings",
                        narrowText = narrowText,
                        touchEditEnabled = touchEditEnabled,
                        onToggleExpanded = { toggleSection("ageRatings") },
                        onNarrowTextChanged = { narrowText = it },
                        onSelectionChanged = { draft = draft.copy(ageRatings = it) },
                    )
                    multiSelectSection(
                        key = "regions",
                        title = "Region",
                        options = choices.regions,
                        selected = draft.regions,
                        expanded = expandedSection == "regions",
                        narrowText = narrowText,
                        touchEditEnabled = touchEditEnabled,
                        onToggleExpanded = { toggleSection("regions") },
                        onNarrowTextChanged = { narrowText = it },
                        onSelectionChanged = { draft = draft.copy(regions = it) },
                    )
                    multiSelectSection(
                        key = "languages",
                        title = "Language",
                        options = choices.languages,
                        selected = draft.languages,
                        expanded = expandedSection == "languages",
                        narrowText = narrowText,
                        touchEditEnabled = touchEditEnabled,
                        onToggleExpanded = { toggleSection("languages") },
                        onNarrowTextChanged = { narrowText = it },
                        onSelectionChanged = { draft = draft.copy(languages = it) },
                    )

                    item(key = "toggle:favorites") {
                        ChoiceRow(
                            label = "Favorites only",
                            selected = draft.favoritesOnly,
                            radio = false,
                            onClick = { draft = draft.copy(favoritesOnly = !draft.favoritesOnly) },
                        )
                    }
                    item(key = "toggle:achievements") {
                        ChoiceRow(
                            label = "Has RetroAchievements",
                            selected = draft.achievementsOnly,
                            radio = false,
                            onClick = { draft = draft.copy(achievementsOnly = !draft.achievementsOnly) },
                        )
                    }
                }

                Spacer(modifier = Modifier.height(12.dp))
                Row(modifier = Modifier.fillMaxWidth(), verticalAlignment = Alignment.CenterVertically) {
                    TextButton(
                        onClick = {
                            // Sort order and search text are set outside this dialog, so they stay.
                            draft = RomFilters(searchTerm = draft.searchTerm, sort = draft.sort)
                            yearFromText = ""
                            yearToText = ""
                        },
                        modifier = Modifier.tvButtonFocus().testTag("rom_filter_clear"),
                    ) {
                        Text("Clear all", color = RommTvColors.Romm300)
                    }
                    Spacer(modifier = Modifier.weight(1f))
                    TextButton(onClick = onDismiss, modifier = Modifier.tvButtonFocus().testTag("rom_filter_cancel")) {
                        Text("Cancel", color = RommTvColors.Romm300)
                    }
                }
            }
        }
    }
}

/**
 * One collapsible multi-select section of the filter dialog: a header row, then (when
 * expanded) an optional narrowing text box and one checkbox row per choice.
 *
 * Emitted straight into the dialog's [LazyColumn] rather than as a nested list, so a
 * section with hundreds of choices stays lazy. A selected value is always listed, even
 * if it is missing from [options] (choices still loading or failed to load), so it can
 * be seen and switched off. The section is skipped when it has nothing to show.
 *
 * While expanded, the header is pinned to the top of the list, so a long section
 * (developers run to hundreds) can be collapsed from anywhere inside it instead of
 * scrolling all the way back up.
 */
@OptIn(ExperimentalFoundationApi::class)
private fun LazyListScope.multiSelectSection(
    key: String,
    title: String,
    options: List<String>,
    selected: Set<String>,
    expanded: Boolean,
    narrowText: String,
    touchEditEnabled: Boolean,
    onToggleExpanded: () -> Unit,
    onNarrowTextChanged: (String) -> Unit,
    onSelectionChanged: (Set<String>) -> Unit,
) {
    val known = options.toSet()
    val all = selected.filter { it !in known } + options
    if (all.isEmpty()) return

    val header: @Composable () -> Unit = {
        SectionHeader(
            title = title,
            summary = selectionSummary(selected),
            active = selected.isNotEmpty(),
            expanded = expanded,
            onClick = onToggleExpanded,
        )
    }
    if (!expanded) {
        item(key = "section:$key") { header() }
        return
    }
    stickyHeader(key = "section:$key") {
        // Opaque, so the choices scrolling underneath do not show through the pinned header.
        Box(modifier = Modifier.fillMaxWidth().background(RommTvColors.NightHi)) { header() }
    }

    if (all.size > NARROW_FIELD_THRESHOLD) {
        item(key = "narrow:$key") {
            ControllerFriendlyTextField(
                value = narrowText,
                onValueChange = onNarrowTextChanged,
                placeholder = { Text("Type to narrow this list", color = RommTvColors.TextSecondary) },
                touchEditEnabled = touchEditEnabled,
                singleLine = true,
                keyboardOptions = KeyboardOptions(imeAction = ImeAction.Done),
                modifier = Modifier
                    .fillMaxWidth()
                    .padding(start = 24.dp, end = 12.dp, bottom = 4.dp)
                    .testTag("rom_filter_narrow_$key"),
                colors = filterFieldColors(),
            )
        }
    }

    val needle = narrowText.trim()
    val visible = if (needle.isEmpty()) all else all.filter { it.contains(needle, ignoreCase = true) }
    if (visible.isEmpty()) {
        item(key = "empty:$key") {
            Text(
                text = "Nothing in this list matches \"$needle\"",
                style = MaterialTheme.typography.bodyMedium,
                color = RommTvColors.TextSecondary,
                modifier = Modifier.padding(start = 36.dp, top = 8.dp, bottom = 8.dp),
            )
        }
    }
    items(visible, key = { "option:$key:$it" }) { option ->
        val isSelected = option in selected
        ChoiceRow(
            label = option,
            selected = isSelected,
            radio = false,
            onClick = { onSelectionChanged(if (isSelected) selected - option else selected + option) },
            modifier = Modifier.padding(start = 12.dp),
        )
    }
}

@Composable
private fun SectionHeader(
    title: String,
    summary: String,
    active: Boolean,
    expanded: Boolean,
    onClick: () -> Unit,
) {
    FocusableRow(onClick = onClick, selected = null, role = Role.Button) {
        Column(modifier = Modifier.weight(1f)) {
            Text(text = title, style = MaterialTheme.typography.titleMedium, color = RommTvColors.TextPrimary)
            Text(
                text = summary,
                style = MaterialTheme.typography.bodySmall,
                color = if (active) RommTvColors.Romm300 else RommTvColors.TextSecondary,
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
            )
        }
        Icon(
            imageVector = if (expanded) Icons.Filled.ExpandLess else Icons.Filled.ExpandMore,
            contentDescription = if (expanded) "Collapse" else "Expand",
            tint = RommTvColors.TextSecondary,
        )
    }
}

/** A checkbox ([radio] false) or radio ([radio] true) row. */
@Composable
private fun ChoiceRow(
    label: String,
    selected: Boolean,
    radio: Boolean,
    onClick: () -> Unit,
    modifier: Modifier = Modifier,
) {
    FocusableRow(
        onClick = onClick,
        selected = selected,
        role = if (radio) Role.RadioButton else Role.Checkbox,
        modifier = modifier,
    ) {
        Icon(
            imageVector = when {
                radio && selected -> Icons.Filled.RadioButtonChecked
                radio -> Icons.Filled.RadioButtonUnchecked
                selected -> Icons.Filled.CheckBox
                else -> Icons.Filled.CheckBoxOutlineBlank
            },
            contentDescription = null,
            tint = if (selected) RommTvColors.Romm300 else RommTvColors.TextSecondary,
            modifier = Modifier.size(22.dp),
        )
        Spacer(modifier = Modifier.width(12.dp))
        Text(
            text = label,
            style = MaterialTheme.typography.bodyLarge,
            color = RommTvColors.TextPrimary,
            maxLines = 2,
            overflow = TextOverflow.Ellipsis,
        )
    }
}

/**
 * A full-width, at-least-48dp row that is clickable by touch and focusable by D-pad,
 * with the same focus colors as the grid's back button. [selected] non-null makes it a
 * selectable (checkbox/radio) row for accessibility services.
 */
@Composable
private fun FocusableRow(
    onClick: () -> Unit,
    selected: Boolean?,
    role: Role,
    modifier: Modifier = Modifier,
    content: @Composable RowScope.() -> Unit,
) {
    val interactionSource = remember { MutableInteractionSource() }
    val isFocused by interactionSource.collectIsFocusedAsState()
    val shape = RoundedCornerShape(10.dp)
    val indication = LocalIndication.current
    val interaction = if (selected != null) {
        Modifier.selectable(
            selected = selected,
            interactionSource = interactionSource,
            indication = indication,
            role = role,
            onClick = onClick,
        )
    } else {
        Modifier.clickable(
            interactionSource = interactionSource,
            indication = indication,
            role = role,
            onClick = onClick,
        )
    }
    Row(
        modifier = modifier
            .fillMaxWidth()
            .clip(shape)
            .background(if (isFocused) RommTvColors.Romm600.copy(alpha = 0.35f) else Color.Transparent)
            .then(if (isFocused) Modifier.border(BorderStroke(2.dp, RommTvColors.Romm500), shape) else Modifier)
            .then(interaction)
            .heightIn(min = 48.dp)
            .padding(horizontal = 12.dp, vertical = 8.dp),
        verticalAlignment = Alignment.CenterVertically,
        content = content,
    )
}
