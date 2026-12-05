package com.ashfall.game.game

import kotlin.math.PI
import kotlin.math.abs
import kotlin.math.atan2
import kotlin.math.hypot
import kotlin.math.roundToInt
import com.ashfall.game.talk.Campaign

/** Someone standing in the world, as the engine describes them (talkTarget / nearbyPerson). */
data class TalkTarget(
    val key: String,          // stable per person: "<structure id>:<n>"
    val mesh: String,         // their character model
    val role: String,         // "innkeeper", "gate guard", ...
    val place: String,        // the village / city / camp they belong to
    val placeKind: String,    // "village", "city", "camp", ...
    val biome: String,        // biome title where they stand
    val metres: Float = 0f,
) {
    companion object {
        /** Parses "<key>|<mesh>|<role>|<place>|<kind>|<biome>[|<metres>]"; null for "". */
        fun parse(s: String): TalkTarget? {
            if (s.isBlank()) return null
            val p = s.split('|')
            if (p.size < 6 || p[0].isEmpty()) return null
            return TalkTarget(p[0], p[1], p[2], p[3], p[4], p[5], p.getOrNull(6)?.toFloatOrNull() ?: 0f)
        }
    }
}

/** Where you stand: "<biome title>|<place>|<kind>". */
data class Place(val biome: String, val name: String, val kind: String) {
    val label: String get() = if (name.isEmpty()) biome else name
    companion object {
        fun parse(s: String): Place {
            val p = s.split('|')
            return Place(p.getOrElse(0) { "" }, p.getOrElse(1) { "" }, p.getOrElse(2) { "" })
        }
    }
}

/** A village, city, outpost... found in the world. */
data class Site(val kind: String, val x: Float, val z: Float, val name: String, val id: String) {
    companion object {
        fun parseList(s: String): List<Site> = s.split(';').mapNotNull { item ->
            val p = item.split('|')
            if (p.size < 5) null
            else Site(p[0], p[1].toFloatOrNull() ?: return@mapNotNull null, p[2].toFloatOrNull() ?: return@mapNotNull null, p[3], p[4])
        }
    }
}

object Compass {
    /** Bearing from (x, z) to (tx, tz), radians clockwise from north (north is -z, east is +x). */
    fun bearing(x: Float, z: Float, tx: Float, tz: Float): Float = atan2(tx - x, -(tz - z))

    /** Where a bearing sits relative to where you're facing, -PI..PI (negative = to the left). */
    fun relative(bearing: Float, yaw: Float): Float {
        // yaw 0 faces north and grows counter-clockwise; the heading clockwise from north is -yaw
        var r = bearing + yaw
        while (r > PI) r -= (2 * PI).toFloat()
        while (r < -PI) r += (2 * PI).toFloat()
        return r
    }

    private val points = listOf("north", "north-east", "east", "south-east", "south", "south-west", "west", "north-west")

    /** "north-east" etc. for a bearing. */
    fun direction(bearing: Float): String {
        var deg = Math.toDegrees(bearing.toDouble())
        if (deg < 0) deg += 360.0
        return points[((deg / 45.0).roundToInt()) % 8]
    }

    /** A rough walking distance as people would say it. */
    fun distance(metres: Float): String = when {
        metres < 150 -> "just nearby"
        metres < 600 -> "a short walk"
        metres < 1500 -> "about ${((metres / 100).roundToInt() * 100)} paces"
        metres < 4000 -> "a long walk, half a day's going"
        else -> "a long journey"
    }

    fun dist(x: Float, z: Float, tx: Float, tz: Float) = hypot(tx - x, tz - z)
}

/** The story's spine: the traveller's situation, in this world's words. No counters, nothing to
 *  collect — the story is what the people say, not a progress bar. (The old ember quest is gone.) */
object Spine {
    /** The objective line: the spine, else the premise, else a nudge to go meet the world. */
    fun objective(c: Campaign?): String {
        val s = c?.spine?.trim().orEmpty()
        if (s.isNotBlank()) return s
        val p = c?.premise?.trim().orEmpty()
        return p.ifBlank { "Go meet the world. Talk to people." }
    }

    /** One lore thread someone could pass on where you stand: a person, a place, a fear — drawn
     *  from the culture whose lands you're in (their own gossip first), else from anyone's.
     *  Deterministic per place so you don't hear a new one every visit. */
    fun thread(c: Campaign?, biome: String, place: String): String {
        val g = c?.lore?.gossipFor(biome).orEmpty().filter { it.isNotBlank() }
        if (g.isEmpty()) return ""
        val h = (biome + "|" + place).hashCode()
        return g[(h umod g.size)]
    }

    private infix fun Int.umod(m: Int) = ((this % m) + m) % m

    fun isClose(a: Float, b: Float, eps: Float = 1e-3f) = abs(a - b) < eps
}
