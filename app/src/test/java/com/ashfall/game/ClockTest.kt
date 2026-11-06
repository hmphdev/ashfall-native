package com.ashfall.game

import com.ashfall.game.game.clockText
import org.junit.Assert.assertEquals
import org.junit.Test

class ClockTest {
    @Test
    fun formatsTheWorldClock() {
        assertEquals("00:00", clockText(0f))
        assertEquals("08:00", clockText(8f))
        assertEquals("08:30", clockText(8.5f))
        assertEquals("12:05", clockText(12.0833f))
        assertEquals("23:59", clockText(23.99f))
    }

    @Test
    fun wrapsIntoTheDay() {
        assertEquals("00:00", clockText(24f))
        assertEquals("23:00", clockText(-1f))
        assertEquals("01:00", clockText(25f))
    }
}
