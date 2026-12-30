package com.romm.androidtv.library.ui

import org.assertj.core.api.Assertions.assertThat
import org.junit.jupiter.api.Test

class LoadMoreOnScrollEndTest {
    @Test
    fun `the page after the first one is loaded right away`() {
        assertThat(shouldLoadMore(lastVisibleIndex = 11, itemCount = 40)).isTrue()
    }

    @Test
    fun `the next page is loaded a page before the end`() {
        assertThat(shouldLoadMore(lastVisibleIndex = 79, itemCount = 120)).isFalse()
        assertThat(shouldLoadMore(lastVisibleIndex = 80, itemCount = 120)).isTrue()
    }

    @Test
    fun `an empty grid loads nothing`() {
        assertThat(shouldLoadMore(lastVisibleIndex = 0, itemCount = 0)).isFalse()
    }
}
