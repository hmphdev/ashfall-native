package com.ashfall.game.talk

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
        appendLine("THE WORLD (fixed): an endless land of plains, forests, redwood groves, deserts, snowy peaks, coasts and")
        appendLine("the burnt Ember Wastes, dotted with villages, walled cities, mountain outposts, oases and ruins. The story")
        appendLine("starts in the village of Ashfall, at the old beacon fire, which has gone out. Seven embers lie scattered")
        appendLine("in stone shrines across the land, one in each kind of country (plains, forest, redwood, desert, mountains,")
        appendLine("snowy peaks, the wastes); bringing all seven home relights the beacon. Weave that into the story.")
        appendLine()
        appendLine("THE KEEPER (first person met, by the Ashfall fire): ${Looks.of("mara")}.")
    }

    /** Fills anything the model left out. */
    private fun complete(c: Campaign, answers: Map<String, String>): Campaign {
        val off = offline(answers, Random(c.title.hashCode()))
        val player = PlayerInfo(
            c.player.name.ifBlank { off.player.name }, c.player.who.ifBlank { off.player.who },
            c.player.why.ifBlank { off.player.why }, c.player.seeking.ifBlank { off.player.seeking },
        )
        val k = c.keeper
        val keeper = PersonInfo(k.name.ifBlank { off.keeper.name }, k.personality.ifBlank { off.keeper.personality },
            k.background.ifBlank { off.keeper.background }, k.knows.ifBlank { off.keeper.knows }, k.greeting.ifBlank { off.keeper.greeting })
        return c.copy(player = player, keeper = keeper, premise = c.premise.ifBlank { off.premise },
            tone = c.tone.ifBlank { off.tone }, lore = c.lore.ifBlank { off.lore })
    }

    fun offline(a: Map<String, String>, rng: Random = Random(a.values.joinToString().hashCode())): Campaign = offlineFor(a, rng)

    companion object {
        /** A small local writer for when no AI is set up: names drawn from the answers' seed. */
        fun offlineFor(a: Map<String, String>, rng: Random = Random(a.values.joinToString().hashCode())): Campaign {
            fun pick(key: String, pool: List<String>) = a[key].orEmpty().takeUnless(Setup::isSurprise) ?: pool.random(rng)
            val tone = pick("tone", listOf("Cozy", "Mysterious", "Adventurous"))
            val player = PlayerInfo(
                pick("name", listOf("Wren", "Ash", "Tamsin", "Juno", "Ilya", "Rue")),
                pick("who", listOf("a wandering mapmaker", "a runaway apprentice", "a courier with no letter left")),
                pick("why", listOf("following a letter", "running from something", "looking for someone")),
                pick("seeking", listOf("a way home", "the truth about the ash", "somewhere to belong")),
            )
            val keeper = PersonInfo(
                listOf("Mara", "Odile", "Vesna", "Hild").random(rng),
                "warm, dry and unhurried, with a long memory",
                "has kept the Ashfall fire all her life and watched the beacon go dark",
                "Ashfall, the beacon above the fire, and the old tale of the seven embers",
                "So you're the one the road brought. Sit a while by the fire.",
            )
            return Campaign(
                "Ashfall", "You arrive at Ashfall, ${player.why}, hoping to find ${player.seeking}. The old beacon " +
                    "above the village fire has gone cold, and the keeper says seven embers must be brought home to light it.",
                tone, player, keeper,
                "Seven embers sleep in stone shrines across the land, one in each kind of country. Carried home together, " +
                    "they relight the beacon of Ashfall.",
            )
        }

        private val SYSTEM = """
            You write the opening of ASHFALL, a real-time open-world game. Answer with ONE JSON object and nothing else:
            {"title": str, "premise": str (max 60 words: the situation the traveller walks into),
             "tone": str (a few words),
             "lore": str (max 50 words: the seven embers and the beacon, in this story's words),
             "player": {"name": str, "who": str, "why": str, "seeking": str},
             "keeper": {"name": str, "personality": str (max 15 words, how they talk),
                        "background": str (max 35 words), "knows": str (max 40 words),
                        "greeting": str (max 20 words, spoken on first meeting)}}
            Fill blank answers with something fitting. Keep it grounded and specific, no grand prophecy, no info dumps.
            Tie what the traveller seeks to the embers. Match the keeper's name to their look.
        """.trimIndent()

        /** Pulls the JSON object out of a reply (tolerates ```json fences and chatter around it). */
        fun extractJson(text: String): String? {
            val a = text.indexOf('{')
            val b = text.lastIndexOf('}')
            return if (a >= 0 && b > a) text.substring(a, b + 1) else null
        }
    }
}
