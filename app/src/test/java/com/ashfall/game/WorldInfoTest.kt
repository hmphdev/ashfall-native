package com.ashfall.game

import com.ashfall.game.game.Compass
import com.ashfall.game.game.Place
import com.ashfall.game.game.SaveState
import com.ashfall.game.game.Site
import com.ashfall.game.game.Spine
import com.ashfall.game.talk.Campaign
import com.ashfall.game.talk.PersonInfo
import com.ashfall.game.talk.PlayerInfo
import com.ashfall.game.talk.WorldFacts
import com.ashfall.game.talk.WorldLore
import org.junit.Assert.assertEquals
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
        val f = WorldFacts.parse("home|Ashfall|lands|PLAINS;FOREST;DESERT|places|village;city;ruins")
        assertEquals("Ashfall", f.home)
        assertEquals(listOf("PLAINS", "FOREST", "DESERT"), f.lands)
        assertEquals(listOf("village", "city", "ruins"), f.places)
    }

    @Test
    fun loreThreadsArePerPlaceAndStable() {
        val lore = WorldLore(cultures = listOf(
            WorldLore.Culture("the settled", listOf("PLAINS"), "debts", "fields",
                listOf(WorldLore.Account("The Age of Roads", "we cut them", "pride")),
                listOf("a stranger asks after maps", "the shrine-keeper's light burns late")),
        ))
        val c = Campaign("T", "p", "tone", PlayerInfo("A", "b", "c", "d"), PersonInfo("K", "x", "y"),
            spine = "You came looking for answers.", lore = lore)
        // the spine stands in as the objective when there is one, else the premise, else a nudge
        assertEquals("You came looking for answers.", Spine.objective(c))
        assertEquals("p", Spine.objective(c.copy(spine = "")))
        assertTrue(Spine.objective(null).contains("Talk to people"))
        // a thread from the local culture's gossip, the same one each visit to the same place
        val a = Spine.thread(c, "PLAINS", "Oakford")
        val b = Spine.thread(c, "PLAINS", "Oakford")
        assertEquals(a, b)
        assertTrue(a == "a stranger asks after maps" || a == "the shrine-keeper's light burns late")
        // no lore written yet: no thread, and no crash
        val bare = Campaign("T", "p", "tone", PlayerInfo("A", "b", "c", "d"), PersonInfo("K", "x", "y"))
        assertEquals("", Spine.thread(bare, "PLAINS", "Oakford"))
    }

    @Test
    fun saveRoundTripsAndCollectsSites() {
        var s = SaveState(seed = 77, x = 1f, z = 2f, yaw = 0.5f, clock = 13.5f)
        s = s.withSites(listOf(Site("village", 1f, 2f, "Oakford", "42"), Site("camp", 0f, 0f, "a camp", "9")))
        s = s.withSites(listOf(Site("village", 1f, 2f, "Oakford", "42")))
        assertEquals(1, s.sites.size)  // camps aren't kept, nothing twice
        s = s.copy(visitedIds = setOf("42"), playSeconds = 600)
        assertEquals(s, SaveState.decode(SaveState.encode(s)))
        // saves written before the clock existed still load, at the default morning
        assertEquals(8f, SaveState.decode("{\"seed\":1}").clock, 1e-4f)
        assertTrue(!SaveState(seed = 3).hasPose)
    }
}
