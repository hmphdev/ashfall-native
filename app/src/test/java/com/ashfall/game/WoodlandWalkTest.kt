package com.ashfall.game

import org.junit.Assert.*
import org.junit.Test

class WoodlandWalkTest {
    @Test fun onlyBalancedAndItsSmoothVariantSelectTheBudget() {
        for (q in Quality.entries) {
            val v = q.settings.toNative()
            assertEquals(18, v.size)
            assertEquals(if (q == Quality.BALANCED || q == Quality.SMOOTH) 1 else 0, v[13])
        }
        assertEquals(0, Quality.BALANCED.settings.copy(outlines = true).toNative()[13])
        // procedural/displacement/fractal/alphaMasking ride at the end (14-17); only HIGH sets them
        assertEquals(1, Quality.HIGH.settings.toNative()[14])
        assertEquals(1, Quality.HIGH.settings.toNative()[15])
        assertEquals(1, Quality.HIGH.settings.toNative()[16])
        assertEquals(1, Quality.HIGH.settings.toNative()[17])
        assertEquals(0, Quality.BALANCED.settings.toNative()[14])
        assertEquals(0, Quality.BALANCED.settings.toNative()[15])
        assertEquals(0, Quality.BALANCED.settings.toNative()[16])
        assertEquals(0, Quality.BALANCED.settings.toNative()[17])
    }
    @Test fun walkStopsStayInTheAuthoredClearingAndItsOakSightline() {
        assertEquals(WoodlandStop.TRAIL, WoodlandStop.entries.first())
        for (view in WoodlandStop.entries) {
            val distance = kotlin.math.hypot((view.x + 8056.48f).toDouble(), (view.z + 3331.59f).toDouble())
            assertTrue(distance < if (view == WoodlandStop.OAKS) 90.0 else 24.0)
            assertTrue(view.pitch in -1.15f..1.15f)
        }
    }
}
