package com.ashfall.game

import com.ashfall.game.game.Compass
import com.ashfall.game.game.Landmarks
import com.ashfall.game.game.Place
import com.ashfall.game.game.Quest
import com.ashfall.game.game.SaveState
import com.ashfall.game.game.Site
import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test
import kotlin.math.PI
import kotlin.math.abs

class WorldInfoTest {
    @Test
    fun bearingsAreClockwiseFromNorth() {
        // north is -z, east is +x
        assertEquals(0f, Compass.bearing(0f, 0f, 0f, -10f), 1e-4f)
        assertEquals((PI / 2).toFloat(), Compass.bearing(0f, 0f, 10f, 0f), 1e-4f)
        assertEquals("east", Compass.direction(Compass.bearing(0f, 0f, 10f, 0f)))
        assertEquals("south-west", Compass.direction(Compass.bearing(0f, 0f, -10f, 10f)))
    }

    @Test
    fun relativeBearingFollowsTheView() {
        // facing north (yaw 0), east is to the right
        assertTrue(Compass.relative((PI / 2).toFloat(), 0f) > 0)
        // yaw +PI/2 faces west: then north is to the right, and east is behind
        assertEquals((PI / 2).toFloat(), Compass.relative(0f, (PI / 2).toFloat()), 1e-4f)
        assertTrue(abs(Compass.relative((PI / 2).toFloat(), (PI / 2).toFloat())) > 3f)
    }

    @Test
    fun parsesEngineStrings() {
        val p = Place.parse("PLAINS|Oakford|village")
        assertEquals("Oakford", p.label)
        assertEquals("PLAINS", Place.parse("PLAINS||").label)
        val sites = Site.parseList("village|10.0|-20.5|Oakford|42;city|1|2|Greyhold Keep|7;bad")
        assertEquals(2, sites.size)
        assertEquals(-20.5f, sites[0].z)
        val lm = Landmarks.parse("0|100|200|PLAINS;1|-50|30|DESERT;home|5|6|Ashfall")
        assertEquals(2, lm.shrines.size)
        assertEquals("Ashfall", lm.home?.title)
    }

    @Test
    fun rumoursPointAtTheNearestUnknownEmber() {
        val lm = Landmarks.parse("0|1000|0|PLAINS;1|0|-300|DESERT;2|0|5000|MOUNTAINS;home|0|0|Ashfall")
        assertEquals(1, Quest.nextRumour(lm, found = 0, revealed = 0, x = 0f, z = 0f)?.biome)
        // already heard of the desert one: the next is the plains
        assertEquals(0, Quest.nextRumour(lm, found = 0, revealed = 0b10, x = 0f, z = 0f)?.biome)
        assertNull(Quest.nextRumour(lm, found = 0b111, revealed = 0, x = 0f, z = 0f))
        assertTrue(Quest.rumourText(lm.shrines[1], 0f, 0f).contains("north"))
    }

    @Test
    fun saveRoundTripsAndCollectsSites() {
        var s = SaveState(seed = 77, x = 1f, z = 2f, yaw = 0.5f, embers = 5, revealed = 7, beacon = false, clock = 13.5f)
        s = s.withSites(listOf(Site("village", 1f, 2f, "Oakford", "42"), Site("camp", 0f, 0f, "a camp", "9")))
        s = s.withSites(listOf(Site("village", 1f, 2f, "Oakford", "42")))
        assertEquals(1, s.sites.size)  // camps aren't kept, nothing twice
        s = s.copy(visitedIds = setOf("42"), playSeconds = 600)
        assertEquals(s, SaveState.decode(SaveState.encode(s)))
        // saves written before the clock existed still load, at the default morning
        assertEquals(8f, SaveState.decode("{\"seed\":1}").clock, 1e-4f)
        assertTrue(!SaveState(seed = 3).hasPose)
        assertEquals("Find the remaining embers. Ask around.", Quest.objective(0b1, false, 0b1))
    }
}
