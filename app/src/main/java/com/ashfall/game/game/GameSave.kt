package com.ashfall.game.game

import android.content.Context
import org.json.JSONArray
import org.json.JSONObject

/**
 * Everything about a playthrough that isn't the story itself: which world (seed), where you stand,
 * which embers you carry and which you've heard of, the places you've found, how long you've played,
 * and the time of day.
 */
data class SaveState(
    val seed: Int,
    val x: Float = Float.NaN, val z: Float = Float.NaN, val yaw: Float = 0f,  // NaN = at the spawn
    val embers: Int = 0,          // found (bit per biome index)
    val revealed: Int = 0,        // heard about: shown on the compass
    val beacon: Boolean = false,
    val sites: List<Site> = emptyList(),  // places discovered (for the map and fast travel)
    val visitedIds: Set<String> = emptySet(),  // places actually walked into (fast travel targets)
    val playSeconds: Long = 0,
    val clock: Float = 8f,        // world time in hours, 0..24
) {
    val hasPose get() = !x.isNaN() && !z.isNaN()

    fun withSites(found: List<Site>): SaveState {
        val known = sites.map { it.id }.toHashSet()
        val add = found.filter { it.id !in known && it.kind != "camp" && it.kind != "shrine" }
        return if (add.isEmpty()) this else copy(sites = sites + add)
    }

    companion object {
        fun encode(s: SaveState): String = JSONObject().apply {
            put("seed", s.seed)
            if (s.hasPose) { put("x", s.x.toDouble()); put("z", s.z.toDouble()); put("yaw", s.yaw.toDouble()) }
            put("embers", s.embers)
            put("revealed", s.revealed)
            put("beacon", s.beacon)
            put("sites", JSONArray().apply {
                for (p in s.sites) put(JSONObject().put("k", p.kind).put("x", p.x.toDouble()).put("z", p.z.toDouble())
                    .put("n", p.name).put("id", p.id))
            })
            put("visited", JSONArray(s.visitedIds.toList()))
            put("play", s.playSeconds)
            put("clock", s.clock.toDouble())
        }.toString()

        fun decode(raw: String): SaveState {
            val o = JSONObject(raw)
            val sites = ArrayList<Site>()
            o.optJSONArray("sites")?.let { a ->
                for (i in 0 until a.length()) {
                    val p = a.optJSONObject(i) ?: continue
                    sites += Site(p.optString("k"), p.optDouble("x").toFloat(), p.optDouble("z").toFloat(), p.optString("n"), p.optString("id"))
                }
            }
            val visited = HashSet<String>()
            o.optJSONArray("visited")?.let { a -> for (i in 0 until a.length()) visited += a.optString(i) }
            return SaveState(
                seed = o.optInt("seed", 1),
                x = if (o.has("x")) o.optDouble("x").toFloat() else Float.NaN,
                z = if (o.has("z")) o.optDouble("z").toFloat() else Float.NaN,
                yaw = o.optDouble("yaw", 0.0).toFloat(),
                embers = o.optInt("embers"),
                revealed = o.optInt("revealed"),
                beacon = o.optBoolean("beacon"),
                sites = sites,
                visitedIds = visited,
                playSeconds = o.optLong("play"),
                clock = o.optDouble("clock", 8.0).toFloat(),
            )
        }

        fun newWorld(): SaveState = SaveState(seed = (System.nanoTime() xor 0x5DEECE66DL).toInt() and 0x7fffffff or 1)
    }
}

class SaveStore(context: Context) {
    private val prefs = context.getSharedPreferences("ashfall_save", Context.MODE_PRIVATE)

    fun load(): SaveState? = prefs.getString("save", null)?.let { runCatching { SaveState.decode(it) }.getOrNull() }
    fun save(s: SaveState) = prefs.edit().putString("save", SaveState.encode(s)).apply()
    fun clear() = prefs.edit().clear().apply()
}
