package com.ashfall.game.talk

import android.content.Context
import com.ashfall.game.Biome
import org.json.JSONArray
import org.json.JSONObject

/**
 * A campaign: who the player is, what the story is about, and who everyone in the world is. Nothing
 * about the people is hardcoded: the cast is written (by the LLM, or by a small local fallback) from
 * the player's answers to the starting questions, and saved here.
 *
 * What IS fixed is the world: which character model stands where (World::addCharacter / makeCamp in
 * the engine) and what each place looks like. Those are [World.slots] and [World.place].
 */
data class Campaign(
    val title: String,
    val premise: String,                   // two or three sentences: the situation the player walks into
    val tone: String,
    val player: PlayerInfo,
    val people: Map<String, PersonInfo>,   // by mesh name: one person per character model
    val roles: Map<String, SlotRole>,      // by slot key "<biome>/<mesh>": what they're doing there
)

data class PlayerInfo(val name: String, val who: String, val why: String, val seeking: String)

data class PersonInfo(val mesh: String, val name: String, val personality: String, val background: String)

data class SlotRole(val doing: String, val knows: String, val greeting: String)

/** One person as an NPC sees themselves in one place: what the brain prompts with. */
data class Persona(
    val key: String,
    val name: String,
    val role: String,
    val personality: String,
    val background: String,
    val knows: String,
    val greeting: String,
)

object World {
    /** Who stands where. Must match the engine's biome layouts (biome.cpp). */
    val slots: List<Pair<Biome, String>> = listOf(
        Biome.VILLAGE to "mara", Biome.VILLAGE to "pip", Biome.VILLAGE to "sael", Biome.VILLAGE to "kai",
        Biome.WASTES to "rook",
        Biome.PLAINS to "pip", Biome.DESERT to "sael", Biome.MOUNTAINS to "rook",
        Biome.SNOWY_MOUNTAINS to "kai", Biome.FOREST to "sael", Biome.REDWOOD to "kai",
    )
    val meshes: List<String> get() = slots.map { it.second }.distinct()

    /** Rough look of each character model, so names and roles fit who you see. */
    val looks = mapOf(
        "mara" to "someone with grey hair in a bun, green top, long brown skirt and a rust-red scarf",
        "pip" to "a small, youthful person with an orange ponytail, cream top and red-brown trousers",
        "sael" to "a dark-skinned person with long white hair in a ponytail, golden slit-pupil eyes, teal top",
        "kai" to "a young person with short dark-brown hair, navy jacket and dark trousers",
        "rook" to "a tall, scowling figure with black hair, red eyes, dark clothes, a worn cloak and old blood stains",
    )

    fun id(b: Biome) = when (b) {
        Biome.PLAINS -> "plains"
        Biome.DESERT -> "desert"
        Biome.MOUNTAINS -> "mountains"
        Biome.SNOWY_MOUNTAINS -> "snowy_mountains"
        Biome.FOREST -> "forest"
        Biome.REDWOOD -> "redwood"
        Biome.VILLAGE -> "village"
        Biome.WASTES -> "wastes"
    }

    fun slotKey(b: Biome, mesh: String) = "${id(b)}/$mesh"

    /** What each place looks like (world data, the same for every campaign). */
    fun place(b: Biome): String = when (b) {
        Biome.PLAINS -> "the plains: a summer meadow under a blue midday sky, oak copses, a river and a pond"
        Biome.DESERT -> "the desert: dunes and sandstone cliffs under a bleached sky, saguaros, an oasis"
        Biome.MOUNTAINS -> "the mountains: rocky ridges and cliffs, snow on the peaks, a river and a lake"
        Biome.SNOWY_MOUNTAINS -> "the snowfields: deep snow, snow-laden pines, a cold clear sky"
        Biome.FOREST -> "the forest: oaks and pines, ferns, a creek, songbirds"
        Biome.REDWOOD -> "the redwood grove: giant red-barked trees, golden light slanting through"
        Biome.VILLAGE -> "Ashfall village at dusk: a few houses with lit windows, a central fire, a lantern, pines all around"
        Biome.WASTES -> "the Ember Wastes: ash falling like snow, glowing cracks, a burnt chapel, an ember-red sky"
    }
}

fun Campaign.persona(b: Biome, mesh: String): Persona {
    val key = World.slotKey(b, mesh)
    val person = people[mesh] ?: PersonInfo(mesh, mesh.replaceFirstChar { it.uppercase() }, "friendly and brief", "a traveller")
    val role = roles[key] ?: SlotRole("is resting here", World.place(b), "Hello there.")
    return Persona(key, person.name, role.doing, person.personality, person.background, role.knows, role.greeting)
}

/** Saved campaign + per-person conversation memory, in app-private storage. */
class CampaignStore(context: Context) {
    private val prefs = context.getSharedPreferences("ashfall_campaign", Context.MODE_PRIVATE)

    fun load(): Campaign? = prefs.getString("campaign", null)?.let { runCatching { decode(it) }.getOrNull() }

    fun save(c: Campaign) {
        prefs.edit().clear().putString("campaign", encode(c)).apply()  // a new campaign forgets old chats
    }

    fun clear() = prefs.edit().clear().apply()

    fun history(key: String): List<com.ashfall.game.llm.ChatMsg> {
        val raw = prefs.getString("chat:$key", null) ?: return emptyList()
        return runCatching {
            val a = JSONArray(raw)
            (0 until a.length()).map { a.getJSONObject(it).let { o -> com.ashfall.game.llm.ChatMsg(o.getString("r"), o.getString("t")) } }
        }.getOrDefault(emptyList())
    }

    fun saveHistory(key: String, msgs: List<com.ashfall.game.llm.ChatMsg>) {
        val a = JSONArray()
        for (m in msgs.takeLast(24)) a.put(JSONObject().put("r", m.role).put("t", m.text))
        prefs.edit().putString("chat:$key", a.toString()).apply()
    }

    companion object {
        fun encode(c: Campaign): String = JSONObject().apply {
            put("title", c.title)
            put("premise", c.premise)
            put("tone", c.tone)
            put("player", JSONObject().put("name", c.player.name).put("who", c.player.who).put("why", c.player.why)
                .put("seeking", c.player.seeking))
            put("people", JSONArray().apply {
                for (p in c.people.values) put(JSONObject().put("mesh", p.mesh).put("name", p.name)
                    .put("personality", p.personality).put("background", p.background))
            })
            put("places", JSONArray().apply {
                for ((k, r) in c.roles) put(JSONObject().put("slot", k).put("doing", r.doing).put("knows", r.knows)
                    .put("greeting", r.greeting))
            })
        }.toString()

        /** Reads a saved campaign, or the JSON the LLM wrote (same shape; `player` may be absent there). */
        fun decode(raw: String, player: PlayerInfo? = null): Campaign {
            val o = JSONObject(raw)
            val pl = o.optJSONObject("player")
            val people = LinkedHashMap<String, PersonInfo>()
            o.optJSONArray("people")?.let { a ->
                for (i in 0 until a.length()) {
                    val p = a.optJSONObject(i) ?: continue
                    val mesh = p.optString("mesh").lowercase().trim()
                    if (mesh !in World.meshes) continue
                    people[mesh] = PersonInfo(mesh, p.optString("name").ifBlank { mesh.replaceFirstChar { it.uppercase() } },
                        p.optString("personality"), p.optString("background"))
                }
            }
            val roles = LinkedHashMap<String, SlotRole>()
            o.optJSONArray("places")?.let { a ->
                for (i in 0 until a.length()) {
                    val p = a.optJSONObject(i) ?: continue
                    roles[p.optString("slot").lowercase().trim()] =
                        SlotRole(p.optString("doing"), p.optString("knows"), p.optString("greeting"))
                }
            }
            return Campaign(
                title = o.optString("title").ifBlank { "Ashfall" },
                premise = o.optString("premise"),
                tone = o.optString("tone"),
                player = player ?: PlayerInfo(pl?.optString("name").orEmpty(), pl?.optString("who").orEmpty(),
                    pl?.optString("why").orEmpty(), pl?.optString("seeking").orEmpty()),
                people = people,
                roles = roles,
            )
        }
    }
}
