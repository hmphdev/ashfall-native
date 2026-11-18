package com.ashfall.game.talk

import com.ashfall.game.game.TalkTarget
import com.ashfall.game.llm.ChatMsg
import com.ashfall.game.llm.LlmRouter
import kotlin.random.Random

/**
 * Writes the people of the endless world as you meet them: one short persona per person (their name,
 * how they talk, their story, what they know), fitted to their look, their role and where they live.
 * Written once, by the LLM if one is set up (else locally), then remembered.
 */
class PeopleWriter(private val router: LlmRouter, private val store: CampaignStore) {

    /** The persona for someone, writing it first if they've never been met. */
    suspend fun persona(c: Campaign, t: TalkTarget): Persona {
        if (t.isKeeper()) return c.keeperPersona(t)
        store.person(t.key)?.let { return it.persona(t) }
        val p = if (router.hasProviders()) {
            try {
                write(c, t) ?: offline(t)
            } catch (e: kotlinx.coroutines.CancellationException) {
                throw e
            } catch (_: Exception) {
                offline(t)
            }
        } else offline(t)
        store.savePerson(t.key, p)
        return p.persona(t)
    }

    /** Without waiting: the saved persona, or the offline one (not saved, so the LLM can still write them). */
    fun quick(c: Campaign, t: TalkTarget): Persona =
        if (t.isKeeper()) c.keeperPersona(t) else (store.person(t.key) ?: offline(t)).persona(t)

    private suspend fun write(c: Campaign, t: TalkTarget): PersonInfo? {
        val req = buildString {
            appendLine("THE STORY (${c.tone}): ${c.premise}")
            if (c.lore.isNotBlank()) appendLine("LORE: ${c.lore}")
            appendLine()
            appendLine("Write ONE person the traveller is about to meet:")
            appendLine("- look: ${Looks.of(t.mesh)}")
            appendLine("- role: ${t.role}")
            appendLine("- lives at: ${t.place.ifBlank { "nowhere in particular" }} (a ${t.placeKind.ifBlank { "spot" }} in the ${t.biome.lowercase()})")
        }
        val res = router.stream(SYSTEM, listOf(ChatMsg("user", req)), maxTokens = 400, temperature = 1.0) {}
        val json = CampaignWriter.extractJson(res.text) ?: return null
        val p = CampaignStore.decodePerson(org.json.JSONObject(json))
        return if (p.name.isBlank()) null else p
    }

    companion object {
        private val SYSTEM = """
            You write people for ASHFALL, a real-time open-world game. Answer with ONE JSON object and nothing else:
            {"name": str, "personality": str (max 15 words, how they talk),
             "background": str (max 35 words: who they are and one personal want or worry),
             "knows": str (max 40 words: their place and surroundings, plus one local rumour or lead),
             "greeting": str (max 20 words, spoken on first meeting, in their voice)}
            Match the name and manner to their look and role. Grounded and specific, no prophecy, no info dumps.
        """.trimIndent()

        private val first = listOf("Bram", "Odile", "Tove", "Nell", "Corin", "Isk", "Vesna", "Hal", "Maren", "Edda", "Piet",
            "Sola", "Ivo", "Runa", "Teodor", "Agnes", "Lio", "Wynn", "Dagny", "Oren", "Saffi", "Kestrel", "Bo", "Mira",
            "Anselm", "Greta", "Jory", "Liesl", "Fenn", "Yara")
        private val manner = listOf("warm and unhurried", "quick, curious and chatty", "quiet, precise and watchful",
            "plain-spoken and steady", "gruff, blunt and secretly kind", "playful and a little sly", "tired but polite",
            "loud, cheerful and nosy", "wary of strangers at first")

        /** A local persona from the key's seed, for when there's no AI (or it failed). */
        fun offline(t: TalkTarget): PersonInfo {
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
            return PersonInfo(
                name, manner.random(rng),
                "$name is the ${t.role} of $what and knows everyone's business there",
                "$what, in the ${t.biome.lowercase()}, and the roads around it",
                greeting,
            )
        }
    }
}
