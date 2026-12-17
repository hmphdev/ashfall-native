package com.ashfall.game

import org.junit.Assert.*
import org.junit.Test

class SmoothGraphicsTest {
    @Test fun existingSavedPresetsKeepTheirNumbers() {
        assertEquals(listOf(Quality.BATTERY, Quality.BALANCED, Quality.HIGH), Quality.entries.take(3))
        assertEquals(720, Quality.BALANCED.settings.resolution)
    }

    @Test fun smoothKeepsTheSceneAndUsesTheSelectedBuffer() {
        val native = Quality.BALANCED.settings
        val smooth = Quality.SMOOTH.settings
        assertSame(Quality.SMOOTH, smooth.preset())
        assertTrue(smooth.resolution in GraphicsSettings.RESOLUTIONS)
        assertTrue(smooth.resolution in 540 until native.resolution)
        assertEquals(smooth.resolution, smooth.renderShort(720))
        assertEquals(480, smooth.renderShort(480))
        assertEquals(smooth.resolution, smooth.renderShort(720, 1280))
        assertEquals(512, smooth.renderShort(1080, 2340))
        assertEquals(720, native.renderShort(1080, 2340))
        assertEquals(480, smooth.renderShort(480, 800))
        assertTrue(smooth.sunShafts && smooth.fxaa)
        assertEquals(native.shadows, smooth.shadows)
        assertEquals(native.anisotropy, smooth.anisotropy)
        assertEquals(native.grassDistance, smooth.grassDistance)
        assertEquals(native.detailDistance, smooth.detailDistance)
        assertEquals(0, smooth.dynamicFps)
        assertFalse(smooth.engineUpscales(720)) // Android scales the world buffer, not the UI.
        val values = smooth.toNative()
        assertEquals(1, values[7]) // FXAA
        assertEquals(1, values[8]) // sun shafts
        assertEquals(smooth.resolution, values[9])
        assertEquals(1, values[13]) // same woodland budget and draw distances as Balanced
    }
}
