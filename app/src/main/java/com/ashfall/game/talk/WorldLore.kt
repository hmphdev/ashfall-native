package com.ashfall.game.talk

import org.json.JSONArray
import org.json.JSONObject

/**
 * The deep lore of ONE world, written once at its making by the lore passes (LoreWriter) and kept
 * by the GM — never handed out whole. The shape follows what makes lore feel real rather than
 * decorated:
 *
 *   - a dated CAUSAL CHAIN of ages, each one's ending the next one's cause (no fact list);
 *   - cultures are debris of that history, mapped to the real biomes of this world, each carrying
 *     their own biased versions of the great events — some canonically wrong, none arbitrated;
 *   - a present that is a frozen, unresolved conflict everyone is living inside;
 *   - secrets held by almost no one, to be dug out of the right person.
 *
 * People are written from their culture's SLICE (PeopleWriter), not from this document; dialogue
 * gets persona + slice only. The GM holds the truth; no character does.
 */
data class WorldLore(
    val world: String = "",        // what the people of this world call the land itself
    val ages: List<Age> = emptyList(),
    val magic: Magic = Magic(),
    val shrines: String = "",      // what the stone shrines scattered over the land are, here
    val cultures: List<Culture> = emptyList(),
    val figures: List<Figure> = emptyList(),
    val present: Present = Present(),
    val secrets: List<Secret> = emptyList(),
) {
    /** The culture whose lands include this biome title (case-tolerant), or null. */
    fun cultureFor(biomeTitle: String): Culture? {
        val b = biomeTitle.trim().lowercase()
        return cultures.firstOrNull { c -> c.lands.any { it.trim().lowercase() == b } }
            ?: cultures.firstOrNull { c -> c.lands.any { l -> b.contains(l.trim().lowercase()) || l.trim().lowercase().contains(b) } }
    }

    /** Any gossip worth passing on by someone of this biome (culture's own first, then anyone's). */
    fun gossipFor(biomeTitle: String): List<String> {
        val own = cultureFor(biomeTitle)?.gossip.orEmpty()
        val others = cultures.flatMap { it.gossip }.filter { it !in own }
        return (own + others).filter { it.isNotBlank() }
    }

    /** The one thing strangers get told everywhere: the present situation in this world's words. */
    val commonTale: String get() = present.everyone

    fun encode(): JSONObject = Companion.encode(this)

    data class Age(
        val name: String,       // "The Age of ..." — the name people use
        val span: String,       // how long ago / how long, as people count it
        val happened: String,   // what ACTUALLY happened (the GM's private truth)
        val ended: String,       // what it left behind — the cause of the next age
    )

    data class Magic(
        val rules: String = "",   // what it can do and, more important, what it cannot
        val cost: String = "",   // what using it takes out of someone
        val who: String = "",    // who may use it and who is forbidden, and why
    )

    data class Culture(
        val name: String,
        val lands: List<String>,     // real biome titles this people inhabits (e.g. "PLAINS")
        val values: String,          // what they prize, fear and refuse
        val living: String,          // the material life: what they eat, trade, fight over
        val accounts: List<Account>, // their versions of the great events
        val gossip: List<String>,    // 2-3 things its members pass around now
    ) {
        /** Their version of an event by the age/event name (case-tolerant), or null. */
        fun accountFor(event: String): Account? {
            val e = event.trim().lowercase()
            return accounts.firstOrNull { it.event.trim().lowercase().contains(e) || e.contains(it.event.trim().lowercase()) }
        }
    }

    /** One culture's version of one event: the biased transmission, never arbitrated. */
    data class Account(
        val event: String,   // the event's name, matching an Age or the present
        val claim: String,   // what they say happened
        val skew: String,    // why theirs differs (pride, defeat, distance, scripture)
    )

    data class Figure(
        val name: String,
        val alive: Boolean = false,
        val note: String,    // who they were / are, and who says what about them
    )

    data class Present(
        val everyone: String = "",   // the one account of "how things are" shared by all strangers
        val conflict: String = "",  // the unresolved thing the whole world is stuck inside
        val tension: List<String> = emptyList(), // where and how it is felt day to day
    )

    /** A truth almost nobody holds; who could plausibly carry it, and what they'd want first. */
    data class Secret(
        val what: String,
        val who: String,      // the kind of person who might know
        val price: String = "",  // what it costs them to tell it
    )

    companion object {
        fun encode(l: WorldLore): JSONObject = JSONObject().apply {
            put("world", l.world)
            put("ages", l.ages.map { JSONObject().put("name", it.name).put("span", it.span)
                .put("happened", it.happened).put("ended", it.ended) }.let { JSONArray(it) })
            put("magic", JSONObject().put("rules", l.magic.rules).put("cost", l.magic.cost).put("who", l.magic.who))
            put("shrines", l.shrines)
            put("cultures", l.cultures.map { c ->
                JSONObject().put("name", c.name).put("lands", JSONArray(c.lands)).put("values", c.values)
                    .put("living", c.living)
                    .put("accounts", c.accounts.map { JSONObject().put("event", it.event).put("claim", it.claim).put("skew", it.skew) }.let { JSONArray(it) })
                    .put("gossip", JSONArray(c.gossip))
            }.let { JSONArray(it) })
            put("figures", l.figures.map { JSONObject().put("name", it.name).put("alive", it.alive).put("note", it.note) }.let { JSONArray(it) })
            put("present", JSONObject().put("everyone", l.present.everyone).put("conflict", l.present.conflict)
                .put("tension", JSONArray(l.present.tension)))
            put("secrets", l.secrets.map { JSONObject().put("what", it.what).put("who", it.who).put("price", it.price) }.let { JSONArray(it) })
        }

        /** Reads the lore the LLM wrote or the save holds; tolerates anything missing. */
        fun decode(raw: String?): WorldLore {
            if (raw.isNullOrBlank()) return WorldLore()
            return runCatching { decode(JSONObject(raw)) }.getOrDefault(WorldLore())
        }

        fun decode(o: JSONObject?): WorldLore {
            if (o == null) return WorldLore()
            val magic = o.optJSONObject("magic")
            val present = o.optJSONObject("present")
            return WorldLore(
                world = o.optString("world"),
                ages = o.optJSONArray("ages").map { a ->
                    Age(a.optString("name"), a.optString("span"), a.optString("happened"), a.optString("ended"))
                },
                magic = Magic(magic?.optString("rules").orEmpty(), magic?.optString("cost").orEmpty(),
                    magic?.optString("who").orEmpty()),
                shrines = o.optString("shrines"),
                cultures = o.optJSONArray("cultures").map { c ->
                    Culture(
                        name = c.optString("name"),
                        lands = c.optJSONArray("lands")?.mapNotNull { it as? String }.orEmpty(),
                        values = c.optString("values"),
                        living = c.optString("living"),
                        accounts = c.optJSONArray("accounts").map { acc ->
                            Account(acc.optString("event"), acc.optString("claim"), acc.optString("skew"))
                        },
                        gossip = c.optJSONArray("gossip")?.mapNotNull { it as? String }.orEmpty(),
                    )
                },
                figures = o.optJSONArray("figures").map { f ->
                    Figure(f.optString("name"), f.optBoolean("alive", false), f.optString("note"))
                },
                present = Present(present?.optString("everyone").orEmpty(), present?.optString("conflict").orEmpty(),
                    present?.optJSONArray("tension")?.mapNotNull { it as? String }.orEmpty()),
                secrets = o.optJSONArray("secrets").map { s ->
                    Secret(s.optString("what"), s.optString("who"), s.optString("price"))
                },
            )
        }

        /** JSONArray.map with optJSONObject/optString children (org.json has no helpers). */
        private fun <T> JSONArray?.map(f: (JSONObject) -> T): List<T> {
            if (this == null) return emptyList()
            return (0 until length()).mapNotNull { i -> optJSONObject(i)?.let(f) }
        }

        private fun JSONArray(strings: List<String>): JSONArray = org.json.JSONArray().apply { strings.forEach { put(it) } }
        private fun <T> JSONArray(objs: List<JSONObject>): JSONArray = org.json.JSONArray().apply { objs.forEach { put(it) } }
    }
}
