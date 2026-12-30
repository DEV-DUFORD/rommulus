package com.romm.androidtv.library.ui

import org.assertj.core.api.Assertions.assertThat
import org.junit.jupiter.api.Test

class CoverRowsTest {
    private val sonicCd = 0.7f
    private val crash = 1.165f
    private val turok = 1.45f

    private fun place(vararg shapes: Float) =
        placeCovers(shapes.toList(), gridWidth = 1680, spacing = 32, rowHeight = 340f)

    private fun List<PlacedCover>.rowSizes() = groupBy { it.row }.values.map { it.size }

    @Test
    fun `a full row reaches both edges, with the same space between all covers`() {
        val row = place(sonicCd, crash, crash, crash, turok, turok).filter { it.row == 0 }

        assertThat(row).hasSize(4)
        assertThat(row.first().left).isZero()
        assertThat(row.last().left + row.last().width).isEqualTo(1680)
        assertThat(row.zipWithNext { a, b -> b.left - (a.left + a.width) }).containsOnly(32)
        assertThat(row.map { it.height }.distinct()).hasSize(1)
    }

    @Test
    fun `covers keep their shape`() {
        val shapes = floatArrayOf(sonicCd, crash, turok, crash, sonicCd, turok, turok)
        place(*shapes).forEachIndexed { index, cover ->
            assertThat(cover.width.toFloat() / cover.height).isBetween(shapes[index] - 0.01f, shapes[index] + 0.01f)
        }
    }

    @Test
    fun `the spans of a full row add up to the grid, so that the next cover starts a row`() {
        val placed = place(sonicCd, crash, crash, turok, turok, sonicCd, crash, crash, turok)
        val rows = placed.groupBy { it.row }.values
        assertThat(rows.size).isGreaterThan(1)
        assertThat(rows.toList().dropLast(1).map { row -> row.sumOf { it.span } }).containsOnly(1680)
        assertThat(rows.last().sumOf { it.span }).isLessThanOrEqualTo(1680)
    }

    @Test
    fun `covers of one shape line up in columns, the last row included`() {
        val placed = place(*FloatArray(10) { crash })
        assertThat(placed.rowSizes()).containsExactly(4, 4, 2)
        assertThat(placed[8]).isEqualTo(placed[4].copy(row = 2))
        assertThat(placed.map { it.height }.distinct()).hasSize(1)
    }

    @Test
    fun `a few covers aren't blown up to fill the row`() {
        assertThat(place(crash).single().height).isEqualTo(340)
        assertThat(place()).isEmpty()
    }

    @Test
    fun `a cover too wide for the grid gets a row of its own`() {
        val placed = placeCovers(listOf(turok, turok), gridWidth = 300, spacing = 12, rowHeight = 340f)
        assertThat(placed.map { it.row }).containsExactly(0, 1)
        assertThat(placed.map { it.width }).containsOnly(300)
    }

    @Test
    fun `the typical shape is that of most covers, not of the odd one`() {
        assertThat(typicalShape(listOf(crash, sonicCd, crash, crash, turok))).isEqualTo(crash)
        assertThat(typicalShape(emptyList())).isEqualTo(POSTER_SHAPE)
    }

    @Test
    fun `the shape of a card has limits`() {
        assertThat(coverShape(width = 600, height = 500)).isEqualTo(1.2f)
        assertThat(coverShape(width = 1920, height = 1080)).isEqualTo(1.5f)
        assertThat(coverShape(width = 100, height = 900)).isEqualTo(0.5f)
        assertThat(coverShape(width = -1, height = -1)).isNull()
    }
}
