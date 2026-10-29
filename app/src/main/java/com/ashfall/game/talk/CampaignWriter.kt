package com.ashfall.game.talk

import com.ashfall.game.Biome
import com.ashfall.game.llm.ChatMsg
import com.ashfall.game.llm.LlmRouter
import kotlin.random.Random

/**
 * The starting game: a few short questions, then the whole cast written in one go. Deliberately tiny
 * next to roleplay-cli's setup interview (genre, truths, stats, companions...): five questions with
 * tap-to-answer suggestions, every one skippable.
 */
object Setup {
    data class Question(val key: String, val ask: String, val suggestions: List<String>)

    val questions = listOf(
        Question("name", "What should people call you?", listOf("Surprise me")),
        Question("who", "Who are you, in a few words?",
            listOf("A wandering mapmaker", "A runaway apprentice", "A tired old soldier", "Surprise me")),
        Question("why", "Why did you come here?",
            listOf("Following a letter", "Running from something", "Looking for someone", "Surprise me")),
        Question("seeking", "What are you hoping to find?",
            listOf("A way home", "The truth about the ash", "Somewhere to belong", "Surprise me")),
        Question("tone", "How should it feel?", listOf("Cozy", "Mysterious", "Adventurous", "Dark")),
    )

    fun isSurprise(answer: String) = answer.isBlank() || answer.equals("Surprise me", ignoreCase = true) ||
        answer.equals("random", ignoreCase = true) || answer.equals("skip", ignoreCase = true)
}

class CampaignWriter(private val router: LlmRouter) {

    /** Writes the campaign with the LLM; falls back to the local writer if no provider answers usefully. */
    suspend fun write(answers: Map<String, String>, onProgress: (String) -> Unit): Campaign {
        if (!router.hasProviders()) return offline(answers)
        return try {
            onProgress("Writing your story…")
            val res = router.stream(SYSTEM, listOf(ChatMsg("user", request(answers))), maxTokens = 2200, temperature = 0.95) {}
            val json = extractJson(res.text) ?: throw IllegalStateException("no JSON in reply")
            complete(CampaignStore.decode(json), answers)
        } catch (e: kotlinx.coroutines.CancellationException) {
            throw e
        } catch (e: Exception) {
            onProgress("The storyteller is away; improvising…")
            offline(answers)
        }
    }

    private fun request(a: Map<String, String>): String = buildString {
        appendLine("THE TRAVELLER (blank = you choose something good):")
        for (q in Setup.questions) {
            val v = a[q.key].orEmpty().takeUnless(Setup::isSurprise).orEmpty()
            appendLine("- ${q.ask} $v")
        }
        appendLine()
        appendLine("PLACES (fixed): ")
        for (b in Biome.entries) appendLine("- ${World.id(b)}: ${World.place(b)}")
        appendLine()
        appendLine("PEOPLE (character models; the same mesh is the SAME person wherever they stand):")
        for (m in World.meshes) appendLine("- $m: ${World.looks[m]}")
        appendLine()
        appendLine("SLOTS (where each person is met): ${World.slots.joinToString { World.slotKey(it.first, it.second) }}")
    }

    /** Fills anything the model left out so every slot has someone to be. */
    private fun complete(c: Campaign, answers: Map<String, String>): Campaign {
        val off = offline(answers, Random(c.title.hashCode()))
        val player = PlayerInfo(
            c.player.name.ifBlank { off.player.name }, c.player.who.ifBlank { off.player.who },
            c.player.why.ifBlank { off.player.why }, c.player.seeking.ifBlank { off.player.seeking },
        )
        val people = World.meshes.associateWith { m -> c.people[m] ?: off.people.getValue(m) }
        val roles = World.slots.associate { (b, m) ->
            val k = World.slotKey(b, m)
            val r = c.roles[k]
            k to if (r == null || r.doing.isBlank()) off.roles.getValue(k) else r
        }
        return c.copy(player = player, people = people, roles = roles,
            premise = c.premise.ifBlank { off.premise }, tone = c.tone.ifBlank { off.tone })
    }

    fun offline(a: Map<String, String>, rng: Random = Random(a.values.joinToString().hashCode())): Campaign = offlineFor(a, rng)

    companion object {
        /** A small local writer for when no AI is set up: names and roles drawn from the answers' seed. */
        fun offlineFor(a: Map<String, String>, rng: Random = Random(a.values.joinToString().hashCode())): Campaign {
            fun pick(key: String, pool: List<String>) = a[key].orEmpty().takeUnless(Setup::isSurprise) ?: pool.random(rng)
            val tone = pick("tone", listOf("Cozy", "Mysterious", "Adventurous"))
            val player = PlayerInfo(
                pick("name", listOf("Wren", "Ash", "Tamsin", "Juno", "Ilya", "Rue")),
                pick("who", listOf("a wandering mapmaker", "a runaway apprentice", "a courier with no letter left")),
                pick("why", listOf("following a letter", "running from something", "looking for someone")),
                pick("seeking", listOf("a way home", "the truth about the ash", "somewhere to belong")),
            )
            val names = listOf("Mara", "Pip", "Sael", "Kai", "Rook", "Odile", "Bram", "Tove", "Nell", "Corin", "Isk", "Vesna")
                .shuffled(rng)
            val traits = listOf(
                "warm, dry and unhurried", "quick, curious and chatty", "quiet, precise and watchful",
                "plain-spoken and steady", "gruff, blunt and secretly kind", "playful and a little sly",
            ).shuffled(rng)
            val people = World.meshes.mapIndexed { i, m ->
                m to PersonInfo(m, names[i], traits[i % traits.size], "has lived around Ashfall for years and has opinions about it")
            }.toMap()
            val doing = mapOf(
                Biome.VILLAGE to "is spending the evening in Ashfall village",
                Biome.WASTES to "keeps a fire burning against the ash",
                Biome.PLAINS to "is camped by the river on the plains",
                Biome.DESERT to "is camped near the oasis, resting out of the sun",
                Biome.MOUNTAINS to "is camped below the ridges, watching the weather",
                Biome.SNOWY_MOUNTAINS to "is keeping warm by a fire in the snow",
                Biome.FOREST to "is camped among the trees, listening to the birds",
                Biome.REDWOOD to "is camped under the giant trees",
            )
            val roles = World.slots.associate { (b, m) ->
                World.slotKey(b, m) to SlotRole(doing.getValue(b), World.place(b),
                    if (b == Biome.VILLAGE) "Evening. You're not from here." else "Didn't expect anyone out here. Come warm up.")
            }
            return Campaign(
                "Ashfall", "You arrive at Ashfall, ${player.why}, hoping to find ${player.seeking}.", tone, player, people, roles,
            )
        }

        private val SYSTEM = """
            You write the cast for ASHFALL, a real-time open-world game. Answer with ONE JSON object and nothing else:
            {"title": str, "premise": str (max 60 words: the situation the traveller walks into),
             "tone": str (a few words),
             "player": {"name": str, "who": str, "why": str, "seeking": str},
             "people": [{"mesh": str, "name": str, "personality": str (max 15 words, how they talk),
                         "background": str (max 35 words, incl. how they tie into what the traveller seeks)}],
             "places": [{"slot": str (exactly as given), "doing": str (max 20 words, why they are there),
                         "knows": str (max 40 words: the place, plus one lead or rumour for the traveller),
                         "greeting": str (max 20 words, spoken on first meeting)}]}
            Rules: one "people" entry per mesh, one "places" entry per slot. Fill blank answers with something fitting.
            Match names and roles to each model's look. Keep it grounded and specific, no grand prophecy, no info dumps.
            The story should be discovered by talking to people across the places; spread the clues around.
        """.trimIndent()

        /** Pulls the JSON object out of a reply (tolerates ```json fences and chatter around it). */
        fun extractJson(text: String): String? {
            val a = text.indexOf('{')
            val b = text.lastIndexOf('}')
            return if (a >= 0 && b > a) text.substring(a, b + 1) else null
        }
    }
}
