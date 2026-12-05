package com.ashfall.game.talk

import com.ashfall.game.llm.ChatMsg
import com.ashfall.game.llm.LlmRouter
import org.json.JSONObject

/** Engine truth for the storyteller, parsed from NativeEngine.worldFacts(). Never a baked-in list. */
data class WorldFacts(val home: String, val lands: List<String>, val places: List<String>) {
    companion object {
        /** Engine::worldFacts() emits key|value pairs: "home|<name>|lands|<title>;...|places|<kind>;...". */
        fun parse(raw: String): WorldFacts {
            val p = raw.split('|')
            var home = ""
            var lands = emptyList<String>()
            var places = emptyList<String>()
            var i = 0
            while (i + 1 < p.size) {
                when (p[i]) {
                    "home" -> home = p[i + 1]
                    "lands" -> lands = p[i + 1].split(';').filter { it.isNotBlank() }
                    "places" -> places = p[i + 1].split(';').filter { it.isNotBlank() }
                }
                i += 2
            }
            return WorldFacts(home, lands, places)
        }
    }

    /** The fixed-truth block every lore pass starts from. */
    fun describe(): String = buildString {
        appendLine("THE LAND (fixed, engine truth): an endless seeded land whose stretches of country are called")
        appendLine(lands.joinToString("; ") + ".")
        if (places.isNotEmpty())
            appendLine("Along its roads stand ${places.joinToString(", ")} sites — places, not stretches of country.")
        if (home.isNotBlank()) appendLine("The story starts in the village of $home.")
    }
}

/**
 * Writes one world's deep lore in three passes, each pass built on the last so the layers cohere
 * (each one sees everything before it):
 *
 *   I.  THE DEEP PAST — a dated causal chain of ages, each age's ending the next one's cause; the
 *       magic's real rules and costs; what the stone shrines are here. The GM's private truth.
 *   II. THE PEOPLES — cultures as debris of that history, mapped to the real lands of this world,
 *       each carrying its own biased account of the great events: some canonically wrong, and no
 *       one ever settles it. Nobody recites history; they gossip about now.
 *   III. THE PRESENT — the frozen, unresolved conflict the whole world is stuck inside, woven
 *       around the traveller's answers, ending as the campaign's opening.
 *
 * Each pass is one big call, not several small ones: the user's provider pays a slow first token
 * and a fast throughput, so depth is bought with tokens. What makes lore feel real rather than
 * decorated is baked into the prompts: causal chains over fact lists, material life (who eats,
 * who holds violence), consequences visible in the present, biased transmissions instead of a
 * narrator's truth, and doors left deliberately locked.
 */
class LoreWriter(private val router: LlmRouter) {

    /** The lore after all three passes, plus pass III's raw JSON (title, premise, player, keeper, spine). */
    data class Result(val lore: WorldLore, val opening: JSONObject)

    suspend fun write(brief: String, facts: WorldFacts, onProgress: (String) -> Unit): Result {
        val want = brief.trim().take(600)

        onProgress("Writing the first age…")
        val past = ask(PAST, buildString {
            append(facts.describe())
            if (want.isNotBlank())
                appendLine("\nWHAT THE PLAYER WISHES FOR (steer this world's rough shape toward it; never\n echo it back, never name it as a wish, and author everything around it yourself): $want")
        }, maxTokens = THINKING_PAST)
        val lore1 = WorldLore.decode(past)

        onProgress("Peoples take shape…")
        val peoples = ask(PEOPLES, buildString {
            appendLine("THE HISTORY (what actually happened — nobody in the world knows all of this):")
            appendLine(past)
            appendLine()
            appendLine(facts.describe())
        }, maxTokens = THINKING_PEOPLES)
        val lore2 = lore1.copy(cultures = WorldLore.decode(peoples).cultures)

        onProgress("The present…")
        val opening = ask(PRESENT, buildString {
            appendLine("THE HISTORY:")
            appendLine(past)
            appendLine()
            appendLine("THE PEOPLES:")
            appendLine(peoples)
            appendLine()
            appendLine("THE TRAVELLER (blank = you choose something fitting):")
            if (want.isNotBlank())
                appendLine("- what the player wishes for (weave it in as their situation and seeking, and let the\n  world's present bear on it; never quote it back or grant it cleanly): $want")
            appendLine()
            appendLine("THE KEEPER (first person met, by the village fire): ${Looks.of("mara")}.")
        }, maxTokens = THINKING_PRESENT)
        val lore = lore2.copy(present = WorldLore.decode(opening).present)
        return Result(lore, JSONObject(opening))
    }

    private suspend fun ask(system: String, request: String, maxTokens: Int): String {
        val first = router.stream(system, listOf(ChatMsg("user", request)), maxTokens = maxTokens, temperature = 1.0) {}
        extractJson(first.text)?.let { return it }
        // a reasoning model can spend the whole budget thinking and never reach the JSON:
        // one retry with room to spare beats falling back to the shallow offline world
        val second = router.stream(system, listOf(ChatMsg("user", request)), maxTokens = maxTokens * 2, temperature = 1.0) {}
        return extractJson(second.text) ?: throw IllegalStateException("no JSON in reply")
    }

    companion object {
        // Reasoning models spend the token budget on thinking before the answer, and max_tokens caps
        // both together — so the budgets are sized for a model that thinks long and still has room
        // for the whole JSON. Small models simply stop early; max_tokens is a cap, not a target.
        private const val THINKING_PAST = 24000
        private const val THINKING_PEOPLES = 24000
        private const val THINKING_PRESENT = 16000

        /** Pulls the JSON object out of a reply (tolerates ```json fences and chatter around it).
         *  A truncated document — a common provider failure — gets its open brackets closed before
         *  giving up: one missing brace must not cost a whole world. The slice must parse or null. */
        fun extractJson(text: String): String? {
            var t = text.trim()
            while (t.startsWith("```")) t = t.substringAfter('\n', "")   // a leading ```json fence
            while (t.endsWith("```")) t = t.dropLast(3).trimEnd()          // a trailing fence after a cut document
            val a = t.indexOf('{')
            if (a < 0) return null
            // walk to the first balanced close, tracking strings so braces inside text don't count
            var i = a
            var depth = 0
            var inStr = false
            var esc = false
            var end = -1
            while (i < text.length) {
                val c = text[i]
                if (inStr) when {
                    esc -> esc = false
                    c == '\\' -> esc = true
                    c == '"' -> inStr = false
                } else when (c) {
                    '"' -> inStr = true
                    '{', '[' -> depth++
                    '}', ']' -> {
                        depth--
                        if (depth == 0) { end = i; break }
                    }
                }
                i++
            }
            val slice = if (end >= 0) t.substring(a, end + 1) else {
                // unclosed: close whatever is still open, dropping any dangling half-written token
                var inS = false
                var e = false
                val open = ArrayDeque<Char>()
                var last = a
                for (k in a until t.length) {
                    val c = text[k]
                    if (inS) {
                        when {
                            e -> e = false
                            c == '\\' -> e = true
                            c == '"' -> inS = false
                        }
                        last = k
                    } else when (c) {
                        '"' -> { inS = true; last = k }
                        '{' -> { open.addLast('}'); last = k }
                        '[' -> { open.addLast(']'); last = k }
                        '}' -> { open.removeLastOrNull(); last = k }
                        ']' -> { open.removeLastOrNull(); last = k }
                        else -> if (!c.isWhitespace()) last = k
                    }
                }
                buildString {
                    append(t, a, last + 1)
                    if (inS) {
                        // a string cut mid-flight: close it; a trailing backslash would escape
                        // the closing quote, so drop it
                        while (isNotEmpty() && last() == '\\') setLength(length - 1)
                        append('"')
                    } else {
                        while (endsWith(",") || endsWith(" ")) setLength(length - 1)
                    }
                    while (open.isNotEmpty()) append(open.removeLast())
                }
            }
            return try { org.json.JSONObject(slice); slice } catch (e: Exception) { null }
        }

        // ---- I. THE DEEP PAST ---------------------------------------------------------------
        // The GM's private truth. What actually happened is held by the writer and shown to no
        // character whole; people get their cultures' biased versions of it (pass II). The prose
        // sketch before the JSON is room to think: constrained decoding is cheaper when the model
        // has already invented the world before it has to structure it (and on non-reasoning
        // providers it is the only room there is).
        private val PAST = """
            You are a novelist writing the buried history of one world for ASHFALL, a real-time
            open-world game. You hold that exposition is a moral failing: you never explain a
            custom's meaning, only its cost.

            First think on paper: before the JSON, sketch up to 15 lines of plain notes (fragments
            welcome, no braces) sounding out the ages, what each left behind, and what the magic
            takes out of people. Then answer with ONE JSON object and nothing after it:
            {"world": str (max 4 words: what the land's people call the land itself),
             "ages": [
               {"name": str ("The Age of ...", max 6 words),
                "span": str (max 8 words: how long ago, as people count it),
                "happened": str (max 45 words: what ACTUALLY happened - you alone will ever hold this truth),
                "ended": str (max 30 words: what it left behind, which is what causes the next age)}
               ... 3 to 5 ages, oldest first],
             "magic": {"rules": str (max 50 words: what it can do and, above all, what it cannot),
                       "cost": str (max 25 words: what using it takes out of someone),
                       "who": str (max 25 words: who may use it, who is forbidden, and why)},
             "shrines": str (max 40 words: what the old stone shrines scattered over this land actually are),
             "figures": [
               {"name": str, "alive": bool, "note": str (max 25 words: who they were and what they did)}
               ... 2 to 4: people the history still drags behind it],
             "secrets": [
               {"what": str (max 30 words: a truth almost nobody holds),
                "who": str (max 15 words: the kind of person who might carry it),
                "price": str (max 15 words: what it costs them to tell it)}
               ... 1 to 2]}
            Rules of the trade:
            - Causal chains, not a fact list: each age's ending must CAUSE the next, and the last age's
              leftovers must still be visible in how people live now.
            - Consequences over spectacle. No prophecy, no chosen one, no ancient evil stirring, no
              world to save. Ordinary people, material things: who ate, who held violence, what a
              defeat still costs a grandchild.
            - Magic is physics: costs and limits, never a wish machine.
            - This world is not ours and does not share our morals; never wink at the reader about it.
              Institutions that claim to protect people exploit somebody. Every virtue is paid for
              by somebody specific, with a name.
            - Names carry their own sound: a name from one people never sounds like a name from another.
            - Leave one door locked: something in this history is never explained, by you or anyone.
        """.trimIndent()

        // ---- II. THE PEOPLES -----------------------------------------------------------------
        // Cultures are debris of the history: each exists because of something that happened, and
        // each keeps a version of the great events that it needs to believe. Some are wrong. The
        // quota asymmetry is deliberate: equal-shaped demands produce equal-shaped cultures, which
        // is the classic giveaway of generated lore.
        private val PEOPLES = """
            You are an anthropologist from far away, writing the peoples of one world for ASHFALL, a
            real-time open-world game. You never explain a custom's meaning, only its cost.

            First think on paper: before the JSON, sketch up to 12 lines of plain notes (no braces)
            about who these peoples are and what each believes it is owed. Then answer with ONE JSON
            object and nothing after it:
            {"cultures": [
               {"name": str (what they call themselves, max 3 words, in their own sound),
                "lands": [str] (titles copied EXACTLY from THE LAND's list, 1 to 3 each;
                                between them the cultures must cover every land),
                "values": str (max 30 words: what they prize, fear and refuse - including one
                               practice a decent outsider would recoil at, said as they'd say it),
                "living": str (max 30 words: the material life, naming what they import and
                               what they cannot make),
                "accounts": [
                  {"event": str (the name of an age from THE HISTORY, max 6 words),
                   "claim": str (max 30 words: their version of what happened),
                   "skew": str (max 12 words: why theirs differs - defeat, distance, scripture, pride)}
                  ... 1 to 4, and the COUNT MUST DIFFER between cultures: one people gnaws a
                  single event with all of its accounts; another keeps only one, half-remembered
                  and wrong in the details],
                "gossip": [str, ...] (1 to 3 things its people pass around NOW, max 14 words each:
                                      a person, a place, a fear - never a history lesson; vary
                                      every count: at least one culture keeps a single line and at
                                      least one has three)}
               ... 5 to 8 cultures, no two alike, no symmetric depth]}
            Rules of the trade:
            - Cultures are debris of THE HISTORY: shaped by where its events dumped their ancestors,
              by what they eat and who holds power over them. Every one exists BECAUSE of something.
            - Each keeps a biased version of the great events. At most one culture's account of any
              event is fully right; the others are skewed or plain wrong, and nobody ever settles it.
              State each version flatly, the way they'd say it over a fence - never as a correction
              (no "X, not Y" framings).
            - Each people's names share one sound of their own and never sound like another people's.
            - The world does not share our morals; present every practice from inside, as ordinary.
        """.trimIndent()

        // ---- III. THE PRESENT ----------------------------------------------------------------
        // The story is not a quest: the traveller walks into a world already busy with its own
        // frozen, unresolved business, and gets tangled in it without being its centre.
        private val PRESENT = """
            You write the present of one world for ASHFALL, a real-time open-world game: the story a
            traveller walks into. Answer with ONE JSON object and nothing else:
            {"title": str (max 4 words: this story's name),
             "premise": str (max 60 words: the situation the traveller walks into, specific as
                             "The bean-counters came Tuesday; the well has been black since the
                             equinox" - no scene-setting, only what is wrong),
             "tone": str (a few words),
             "spine": str (max 30 words: the traveller's own situation, ongoing - not a quest,
                            nothing to collect, no win, no end; specific as "carrying their
                            mother's ashes to a place they've only heard described"),
             "present": {"everyone": str (max 30 words: the one account of how things are that any
                                          stranger gets told, anywhere),
                         "conflict": str (max 45 words: the unresolved thing the whole world is stuck
                                          inside - older than the traveller, not theirs to solve),
                         "tension": [str, str, str] (max 15 words each: where and how it is felt
                                                     day to day)},
             "player": {"name": str, "who": str, "why": str, "seeking": str},
             "keeper": {"name": str, "personality": str (max 15 words, how they talk),
                        "background": str (max 35 words),
                        "knows": str (max 40 words: ONE fragment of this world - their version of one
                                       event, one piece of now - never the whole truth),
                        "want": str (max 12 words: what they want, right now),
                        "voice": str (max 10 words: signature words or habits of speech, from their work),
                        "sample": [str, str] (two or three lines they'd actually say, about nothing in
                                    particular; write them so someone hearing them without a name would
                                    still know who talks),
                        "never": str (max 12 words: two things they would never say or do),
                        "greeting": str (max 20 words, spoken on first meeting)}}
            Rules of the trade:
            - The present is the last age's debris: a frozen, unresolved conflict everyone lives
              inside. The traveller cannot solve it; they get tangled in it.
            - The world does not revolve around the traveller - it was busy before they came, and
              their seeking brushes the conflict without being its centre.
            - One of the three tensions rests on something people believe that is not true; never
              say which, and never resolve it.
            - Reconcile silently: where THE HISTORY and THE PEOPLES disagree with each other, smooth it.
            - Fill blank answers about the traveller with something fitting, and tie what they seek to
              something real in this world (a person, a place, a grudge - not a destiny).
            - The keeper holds ONE fragment, right or wrong by their own people - and speaks in their
              own full voice: want, signature words, samples, and two things they'd never do.
            - The world does not share our morals and never winks at the reader about it.
        """.trimIndent()
    }
}
