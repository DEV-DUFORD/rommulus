package com.romm.androidtv.library.ui

import org.assertj.core.api.Assertions.assertThat
import org.junit.jupiter.api.Test

class RomGridFocusNavigationTest {
    private val posters = placeCovers(List(18) { POSTER_SHAPE }, gridWidth = 460, spacing = 20, rowHeight = 150f)

    @Test
    fun `moving down retains the card column`() {
        assertThat(posters.count { it.row == 0 }).isEqualTo(4)
        assertThat(positionalGridNeighbor(6, posters, moveDown = true)).isEqualTo(10)
    }

    @Test
    fun `moving up retains the card column`() {
        assertThat(positionalGridNeighbor(14, posters, moveDown = false)).isEqualTo(10)
    }

    @Test
    fun `moving into a shorter last row reaches its nearest card`() {
        assertThat(positionalGridNeighbor(15, posters, moveDown = true)).isEqualTo(17)
    }

    @Test
    fun `among covers of several shapes the nearest one is reached`() {
        val mixed = listOf(
            PlacedCover(row = 0, left = 0, width = 300, height = 200, span = 320),
            PlacedCover(row = 0, left = 320, width = 140, height = 200, span = 140),
            PlacedCover(row = 1, left = 0, width = 140, height = 200, span = 160),
            PlacedCover(row = 1, left = 160, width = 300, height = 200, span = 300),
        )
        assertThat(positionalGridNeighbor(0, mixed, moveDown = true)).isEqualTo(2)
        assertThat(positionalGridNeighbor(1, mixed, moveDown = true)).isEqualTo(3)
        assertThat(positionalGridNeighbor(2, mixed, moveDown = false)).isEqualTo(0)
    }

    @Test
    fun `moving beyond a grid edge leaves focus navigation to Compose`() {
        assertThat(positionalGridNeighbor(2, posters, moveDown = false)).isNull()
        assertThat(positionalGridNeighbor(17, posters, moveDown = true)).isNull()
        assertThat(positionalGridNeighbor(18, posters, moveDown = false)).isNull()
    }
}
