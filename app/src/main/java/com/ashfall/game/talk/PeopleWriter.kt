package com.ashfall.game.talk

import com.ashfall.game.game.TalkTarget
import com.ashfall.game.llm.ChatMsg
import com.ashfall.game.llm.LlmRouter
import kotlin.random.Random

/**
 * Writes the people of the endless world as you meet them: one persona per person, written ONCE
 * from their slice of the world's lore, then remembered. Nobody is handed the deep lore whole —
 * each person gets their culture's biased version of the great events (wrong where their people
 * are wrong, and they don't know it), their place, their trade, and — rarely — one secret they
 * half-know and would only give up for a price.
 */
class PeopleWriter(private val router: LlmRouter, private val store: CampaignStore) {

    /** The persona for someone, writing it first if they've never been met. */
    suspend fun persona(c: Campaign, t: TalkTarget): Persona {
        if (t.isKeeper()) return c.keeperPersona(t)
        store.person(t.key)?.let { return it.persona(t) }
        val p = if (router.hasProviders()) {
            try {
                write(c, t) ?: offline(c, t)
            } catch (e: kotlinx.coroutines.CancellationException) {
                throw e
            } catch (_: Exception) {
                offline(c, t)
            }
        } else offline(c, t)
        store.savePerson(t.key, p)
        return p.persona(t)
    }

    /** Without waiting: the saved persona, or the offline one (not saved, so the LLM can still write them). */
    fun quick(c: Campaign, t: TalkTarget): Persona =
        if (t.isKeeper()) c.keeperPersona(t) else (store.person(t.key) ?: offline(c, t)).persona(t)

    /** Their slice of the lore: culture by biome, one gossip line, rarely a secret. */
    private fun slice(c: Campaign, t: TalkTarget, rng: Random): Slice {
        val lore = c.lore
        val culture = lore.cultureFor(t.biome)
        val gossip = lore.gossipFor(t.biome).randomOrNull(rng) ?: ""
        // one person in eight half-knows one of the world's secrets; which one is fixed by their key
        var what = ""
        var price = ""
        if (lore.secrets.isNotEmpty() && rng.nextInt(8) == 0) {
            val s = lore.secrets[rng.nextInt(lore.secrets.size)]
            what = s.what
            price = s.price.ifBlank { "to someone who'd earned it" }
        }
        return Slice(culture, gossip, what, price)
    }

    private data class Slice(
        val culture: WorldLore.Culture?, val gossip: String,
        val secretWhat: String = "", val secretPrice: String = "",
    )

    private suspend fun write(c: Campaign, t: TalkTarget): PersonInfo? {
        val rng = Random(t.key.hashCode())
        val s = slice(c, t, rng)
        val lore = c.lore
        val req = buildString {
            appendLine("THE STORY (${c.tone}): ${c.premise}")
            if (c.spine.isNotBlank()) appendLine("The traveller's situation: ${c.spine}")
            appendLine()
            val cu = s.culture
            if (cu != null) {
                appendLine("YOUR PEOPLE, the ${cu.name} of the ${cu.lands.joinToString().lowercase()}:")
                appendLine("- they prize and fear: ${cu.values}")
                appendLine("- the living they make: ${cu.living}")
                for (a in cu.accounts)
                    appendLine("- what your people say of ${a.event} (their version; they may be wrong, and don't know it): ${a.claim}")
            }
            appendLine("What your people say of the working of things: ${lore.magic.rules} ${lore.magic.cost}")
            if (lore.shrines.isNotBlank()) appendLine("The old stone shrines here: ${lore.shrines}")
            appendLine("What any stranger gets told about these days: ${lore.present.everyone}")
            appendLine()
            appendLine("Write ONE person the traveller is about to meet:")
            appendLine("- look: ${Looks.of(t.mesh)}")
            appendLine("- role: ${t.role}")
            appendLine("- lives at: ${t.place.ifBlank { "nowhere in particular" }} (a ${t.placeKind.ifBlank { "spot" }} in the ${t.biome.lowercase()})")
            if (s.gossip.isNotBlank()) appendLine("- a thing going round their people just now: $s.gossip")
            if (s.secretWhat.isNotBlank())
                appendLine("- SOMETHING THEY HALF-KNOW (you decide how they came by it; they would only tell it ${s.secretPrice}): ${s.secretWhat}")
        }
        val res = router.stream(SYSTEM, listOf(ChatMsg("user", req)), maxTokens = 6000, temperature = 1.0) {}
        val json = LoreWriter.extractJson(res.text) ?: return null
        val p = CampaignStore.decodePerson(org.json.JSONObject(json))
        return if (p.name.isBlank()) null else p
    }

    companion object {
        private val SYSTEM = """
            You write people for ASHFALL, a real-time open-world game. Answer with ONE JSON object and nothing else:
            {"name": str (in their own people's sound; match their look and role),
             "personality": str (max 15 words, how they talk),
             "want": str (max 12 words: what they want from this talk or from life right now),
             "voice": str (max 10 words: 2 or 3 signature words or habits of speech, from their trade),
             "background": str (max 40 words: who they are, one personal want or worry, and one
                                contradiction they carry - something they believe that they have acted against),
             "beliefs": str (max 55 words: what they hold true of the world, IN THEIR OWN WORDS and
                              coloured by their trade and their people's version - opinion, not history),
             "knows": str (max 40 words: their place and surroundings, plus one local rumour or lead),
             "gossip": str (max 20 words: one thing they'd pass on now),
             "secret": str ("" or max 25 words: what they half-know, in their own guarded words),
             "sample": [str, str] (two or three lines they'd actually say, about nothing in particular,
                          so their rhythm is caught; write them so someone hearing them without a name
                          would still know who talks),
             "never": str (max 12 words: two things they would never say or do),
             "greeting": str (max 20 words, spoken on first meeting, in their voice)}
            Rules of the trade:
            - Their beliefs are STANCE, not scholarship: grievances, prices, half-remembered versions -
              never a lesson, never the whole story. Wrong where their people are wrong, and they don't know it.
            - State everything flatly, the way it would be said over a fence - never as a correction
              (no "X, not Y" framings).
            - Prefer the bare assertion: say only what's so. A denial of a thing nobody asked is the
              weakest sentence in any mouth; allow one antithesis per person, no more.
            - Their voice is idiom and rhythm, never phonetic spelling. The samples are the anchor:
              plain talk, no scene, no narration, no stage directions.
            - Grounded and specific. No prophecy, no destiny, no infodumps.
        """.trimIndent()

        private val first = listOf("Bram", "Odile", "Tove", "Nell", "Corin", "Isk", "Vesna", "Hal", "Maren", "Edda", "Piet",
            "Sola", "Ivo", "Runa", "Teodor", "Agnes", "Lio", "Wynn", "Dagny", "Oren", "Saffi", "Kestrel", "Bo", "Mira",
            "Anselm", "Greta", "Jory", "Liesl", "Fenn", "Yara")
        private val manner = listOf("warm and unhurried", "quick, curious and chatty", "quiet, precise and watchful",
            "plain-spoken and steady", "gruff, blunt and secretly kind", "playful and a little sly", "tired but polite",
            "loud, cheerful and nosy", "wary of strangers at first")

        /** A local persona from the key's seed, for when there's no AI (or it failed). */
        fun offline(c: Campaign, t: TalkTarget): PersonInfo {
            val rng = Random(t.key.hashCode())
            val name = first.random(rng)
            val where = t.place.ifBlank { "the road" }
            val what = when (t.placeKind) {
                "city" -> "the walled city of $where"
                "village" -> "the village of $where"
                "outpost" -> "the watch post $where"
                "oasis" -> "$where, a desert stop"
                "ruins" -> "the $where"
                "camp" -> "a camp on the road"
                else -> where
            }
            val greeting = when (t.placeKind) {
                "camp" -> "Didn't expect anyone out here. Come warm up."
                "city" -> "Mind your purse in the market, stranger."
                "outpost" -> "Halt. Oh, a traveller. Come on then."
                else -> "Evening. You're not from here."
            }
            val culture = c.lore.cultureFor(t.biome)
            val beliefs = culture?.accounts?.firstOrNull()?.let { "${it.claim} At least, that's what we say." }
                ?: c.lore.present.everyone.ifBlank { "the world is what it is, and the roads are long" }
            return PersonInfo(
                name, manner.random(rng),
                "$name is the ${t.role} of $what and knows everyone's business there",
                "$what, in the ${t.biome.lowercase()}, and the roads around it",
                greeting,
                want = "to be left to their own business, mostly",
                voice = listOf("talks in weather and roads", "counts everything twice", "speaks of people by their trades").random(rng),
                beliefs = beliefs,
                gossip = c.lore.gossipFor(t.biome).randomOrNull(rng) ?: "",
                sample = listOf("Fine day for it, whatever it is.", "Road's long. Sit if you're sitting."),
                never = "never begs, and never explains themselves",
            )
        }
    }
}
