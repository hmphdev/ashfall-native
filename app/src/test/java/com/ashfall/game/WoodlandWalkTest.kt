package com.ashfall.game

import org.junit.Assert.*
import org.junit.Test

class WoodlandWalkTest {
    @Test fun onlyBalancedAndItsSmoothVariantSelectTheBudget() {
        for (q in Quality.entries) {
            val v = q.settings.toNative()
            assertEquals(22, v.size)
            assertEquals(if (q == Quality.BALANCED || q == Quality.SMOOTH) 1 else 0, v[13])
        }
        assertEquals(0, Quality.BALANCED.settings.copy(outlines = true).toNative()[13])
        // procedural/displacement/fractal/alphaMasking/pcss/gtao/planarReflection/flowMap
        // ride at the end (14-21); only HIGH sets them
        for (i in 14..21) {
            assertEquals("HIGH[$i]", 1, Quality.HIGH.settings.toNative()[i])
            assertEquals("BALANCED[$i]", 0, Quality.BALANCED.settings.toNative()[i])
        }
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
