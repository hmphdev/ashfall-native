package com.ashfall.game.talk

import android.content.Context
import com.ashfall.game.game.TalkTarget
import com.ashfall.game.llm.ChatMsg
import org.json.JSONArray
import org.json.JSONObject

/**
 * A campaign: who the player is, what the story is about, and the keeper of the first fire you
 * meet. The deep lore of the world lives in `lore` (written once by the lore passes, held by the GM
 * and never handed out whole — see WorldLore); `spine` is the player's own situation in a line or
 * two, the thing the objective shows. Everyone else is written the first time you talk to them
 * (PeopleWriter) and remembered from then on.
 */
data class Campaign(
    val title: String,
    val premise: String,       // two or three sentences: the situation the player walks into
    val tone: String,
    val player: PlayerInfo,
    val keeper: PersonInfo,    // the keeper of the first village fire (mesh "mara")
    val spine: String = "",    // the traveller's situation, in this world's words (the objective line)
    val lore: WorldLore = WorldLore(),
)

data class PlayerInfo(val name: String, val who: String, val why: String, val seeking: String)

data class PersonInfo(
    val name: String,
    val personality: String,
    val background: String,
    val knows: String = "",
    val greeting: String = "",
    val want: String = "",      // what they're after in any talk: the drive shaft of every line
    val voice: String = "",     // their signature words and manner, drawn from their trade
    val beliefs: String = "",   // what they hold true: their people's biased version, in their own words
    val gossip: String = "",    // one thing they'd pass on now (a person, a place, a fear)
    val secret: String = "",   // rare: something they half-know, and what it would cost them to tell
    val sample: List<String> = emptyList(),  // 2-3 lines they'd actually say: the voice anchor
    val never: String = "",     // two things they would never say or do
)

/** One person as the brain prompts with: who they are plus where they stand. */
data class Persona(
    val key: String,
    val name: String,
    val role: String,
    val personality: String,
    val background: String,
    val knows: String,
    val greeting: String,
    val place: String,
    val placeKind: String,
    val biome: String,
    val mesh: String,
    val want: String = "",
    val voice: String = "",
    val beliefs: String = "",
    val gossip: String = "",
    val secret: String = "",
    val sample: List<String> = emptyList(),
    val never: String = "",
)

object Looks {
    /** Rough look of each character model, so names and roles fit who you see. */
    val looks = mapOf(
        "mara" to "someone with grey hair in a bun, green top, long brown skirt and a rust-red scarf",
        "pip" to "a small, youthful person with an orange ponytail, cream top and red-brown trousers",
        "sael" to "a dark-skinned person with long white hair in a ponytail, golden slit-pupil eyes, teal top",
        "kai" to "a young person with short dark-brown hair, navy jacket and dark trousers",
        "rook" to "a tall, scowling figure with black hair, red eyes, dark clothes, a worn cloak and old blood stains",
        "tobin" to "a young guard with cropped brown hair, a steel-grey tunic with silver piping and an earnest stare",
        "corvin" to "a tall, stern captain with grey-streaked silver hair in a deep crimson coat with gold trim",
        "dorrin" to "a smiling dark-skinned merchant with black hair, dressed in teal and gold finery",
        "bram" to "a big, scowling man with sooty dark-red hair in a brown leather-coloured coat",
        "lucan" to "a slim noble with platinum-blond hair in plum velvet and gold, wearing a smug half-smile",
        "hobb" to "a cheerful, tanned farmer with tousled ginger hair and a sage-green work coat",
        "osric" to "a short, weathered old fisherman with white hair and a faded blue-grey oilskin",
        "odile" to "a warm matron with an auburn bun, a rose blouse and a long brown skirt",
        "ysolde" to "a serene priestess with very long pale-gold hair, white vestments and a gold sash",
        "ines" to "a sharp-eyed scholar with dark hair in a tight bun and a long ink-plum skirt",
        "lyra" to "a grinning bard with bright teal hair in a long ponytail, a magenta tunic and a short red cloak",
        "tamsin" to "a lean, wary hunter with short chestnut hair, a scarred cheek and a forest-green hooded cloak",
        "brigid" to "a gentle healer with long moss-green hair, a sage dress and a cream scarf",
        "nell" to "a tiny, scruffy kid with short black hair, a grubby tunic and a mischievous grin",
    )

    fun of(mesh: String) = looks[mesh] ?: "an ordinary-looking person"
}

/** Is this the keeper of the Ashfall fire (written with the campaign rather than on meeting)? */
fun TalkTarget.isKeeper() = mesh == "mara" && role.contains("keeper")

fun Campaign.keeperPersona(t: TalkTarget) = Persona(
    t.key, keeper.name, t.role, keeper.personality, keeper.background, keeper.knows, keeper.greeting,
    t.place, t.placeKind, t.biome, t.mesh,
    keeper.want, keeper.voice, keeper.beliefs, keeper.gossip, keeper.secret, keeper.sample, keeper.never,
)

fun PersonInfo.persona(t: TalkTarget) = Persona(
    t.key, name, t.role, personality, background, knows, greeting, t.place, t.placeKind, t.biome, t.mesh,
    want, voice, beliefs, gossip, secret, sample, never,
)

/** Saved campaign, the people met and per-person conversation memory, in app-private storage. */
class CampaignStore(context: Context) {
    private val prefs = context.getSharedPreferences("ashfall_campaign", Context.MODE_PRIVATE)

    fun load(): Campaign? = prefs.getString("campaign", null)?.let { runCatching { decode(it) }.getOrNull() }

    fun save(c: Campaign) {
        prefs.edit().clear().putString("campaign", encode(c)).apply()  // a new campaign forgets old people and chats
    }

    fun clear() = prefs.edit().clear().apply()

    fun person(key: String): PersonInfo? = prefs.getString("person:$key", null)?.let { runCatching { decodePerson(JSONObject(it)) }.getOrNull() }

    fun savePerson(key: String, p: PersonInfo) = prefs.edit().putString("person:$key", encodePerson(p).toString()).apply()

    fun history(key: String): List<ChatMsg> {
        val raw = prefs.getString("chat:$key", null) ?: return emptyList()
        return runCatching {
            val a = JSONArray(raw)
            (0 until a.length()).map { a.getJSONObject(it).let { o -> ChatMsg(o.getString("r"), o.getString("t")) } }
        }.getOrDefault(emptyList())
    }

    fun saveHistory(key: String, msgs: List<ChatMsg>) {
        val a = JSONArray()
        for (m in msgs.takeLast(24)) a.put(JSONObject().put("r", m.role).put("t", m.text))
        prefs.edit().putString("chat:$key", a.toString()).apply()
    }

    /** How many people you've talked to. */
    fun peopleMet(): Int = prefs.all.keys.count { it.startsWith("chat:") }

    companion object {
        fun encodePerson(p: PersonInfo): JSONObject = JSONObject().put("name", p.name).put("personality", p.personality)
            .put("background", p.background).put("knows", p.knows).put("greeting", p.greeting)
            .put("want", p.want).put("voice", p.voice).put("beliefs", p.beliefs)
            .put("gossip", p.gossip).put("secret", p.secret)
            .put("sample", org.json.JSONArray(p.sample)).put("never", p.never)

        fun decodePerson(o: JSONObject) = PersonInfo(
            o.optString("name"), o.optString("personality"), o.optString("background"), o.optString("knows"), o.optString("greeting"),
            o.optString("want"), o.optString("voice"), o.optString("beliefs"), o.optString("gossip"), o.optString("secret"),
            o.optJSONArray("sample")?.mapNotNull { it as? String }.orEmpty(), o.optString("never"),
        )

        fun encode(c: Campaign): String = JSONObject().apply {
            put("title", c.title)
            put("premise", c.premise)
            put("tone", c.tone)
            put("spine", c.spine)
            put("lore", c.lore.encode())
            put("player", JSONObject().put("name", c.player.name).put("who", c.player.who).put("why", c.player.why)
                .put("seeking", c.player.seeking))
            put("keeper", encodePerson(c.keeper))
        }.toString()

        /** Reads a saved campaign, or the JSON the LLM wrote (same shape). */
        fun decode(raw: String): Campaign {
            val o = JSONObject(raw)
            val pl = o.optJSONObject("player")
            val k = o.optJSONObject("keeper")
            return Campaign(
                title = o.optString("title").ifBlank { "Ashfall" },
                premise = o.optString("premise"),
                tone = o.optString("tone"),
                player = PlayerInfo(pl?.optString("name").orEmpty(), pl?.optString("who").orEmpty(),
                    pl?.optString("why").orEmpty(), pl?.optString("seeking").orEmpty()),
                keeper = k?.let { decodePerson(it) } ?: PersonInfo("", "", ""),
                spine = o.optString("spine"),
                lore = WorldLore.decode(o.optJSONObject("lore")),
            )
        }
    }
}
