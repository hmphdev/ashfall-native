package com.ashfall.game.game

import kotlin.math.PI
import kotlin.math.abs
import kotlin.math.atan2
import kotlin.math.hypot
import kotlin.math.roundToInt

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

/** The ember shrines (one per ember biome) and the home fire, from NativeEngine.landmarks(). */
data class Landmarks(val shrines: List<Shrine>, val home: Shrine?) {
    data class Shrine(val biome: Int, val x: Float, val z: Float, val title: String)
    companion object {
        fun parse(s: String): Landmarks {
            val shrines = ArrayList<Shrine>()
            var home: Shrine? = null
            for (item in s.split(';')) {
                val p = item.split('|')
                if (p.size < 4) continue
                val x = p[1].toFloatOrNull() ?: continue
                val z = p[2].toFloatOrNull() ?: continue
                if (p[0] == "home") home = Shrine(-1, x, z, p[3])
                else shrines += Shrine(p[0].toIntOrNull() ?: continue, x, z, p[3])
            }
            return Landmarks(shrines, home)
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

/** The story's spine: seven embers to find, then the beacon at Ashfall. */
object Quest {
    const val TOTAL = 7

    fun count(mask: Int) = Integer.bitCount(mask)

    fun objective(found: Int, beacon: Boolean, revealed: Int): String = when {
        beacon -> "The beacon burns. The world is yours to wander."
        count(found) >= TOTAL -> "Bring the embers home: light the beacon at Ashfall"
        count(revealed and found.inv()) > 0 -> "Follow the ember on your compass"
        count(found) == 0 -> "Find the seven embers. Ask the people you meet."
        else -> "Find the remaining embers. Ask around."
    }

    /** The nearest ember not yet found or revealed, to be passed on as a rumour; null if none left. */
    fun nextRumour(lm: Landmarks, found: Int, revealed: Int, x: Float, z: Float): Landmarks.Shrine? =
        lm.shrines.filter { (found shr it.biome) and 1 == 0 && (revealed shr it.biome) and 1 == 0 }
            .minByOrNull { Compass.dist(x, z, it.x, it.z) }

    /** How someone would pass on where an ember is. */
    fun rumourText(s: Landmarks.Shrine, x: Float, z: Float): String {
        val dir = Compass.direction(Compass.bearing(x, z, s.x, s.z))
        val d = Compass.dist(x, z, s.x, s.z)
        return "travellers say one of the lost embers burns in a stone shrine in the ${s.title.lowercase()}, " +
            "${Compass.distance(d)} to the $dir of here"
    }

    fun isClose(a: Float, b: Float, eps: Float = 1e-3f) = abs(a - b) < eps
}
