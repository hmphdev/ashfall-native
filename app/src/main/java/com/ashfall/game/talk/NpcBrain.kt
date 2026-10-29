package com.ashfall.game.talk

import com.ashfall.game.llm.ChatMsg
import com.ashfall.game.llm.LlmRouter

/** What is going on around the conversation right now; rebuilt for every request. */
data class LiveContext(
    val weather: String,        // "clear", "light rain", "heavy rain with thunder", "snowing"
    val playerState: String,    // "standing close", "out of breath from running", ...
    val metBefore: Boolean,
    val quest: String = "",     // how the traveller's search for the embers stands
    val rumour: String = "",    // something this person has heard and can pass on (an ember's whereabouts)
)

/**
 * Turns a persona and the live context into prompts, and the model's streamed text back into a
 * spoken line plus a few reply suggestions.
 *
 * This is NOT roleplay-cli's game-master loop: there are no turns, no narration and no tools. The
 * world keeps running; each NPC is one person standing in it who says a line or two out loud, reacts
 * to what is happening (rain starting, you sprinting up, you walking off) and remembers past chats.
 */
class NpcBrain(private val router: LlmRouter) {
    data class Reply(val line: String, val suggestions: List<String>) {
        companion object {
            private val ACTION = Regex("""\*[^*]{1,80}\*""")
            private val PREFIX = Regex("""^\s*[A-Z][a-zA-Z]{1,12}\s*:\s*""")

            /** Splits model text into the spoken line and the `>>` suggestions; cleans up common slips. */
            fun parse(text: String): Reply {
                val cut = text.indexOf(">>")
                var line = if (cut >= 0) text.substring(0, cut) else text
                val sugg = if (cut >= 0) text.substring(cut + 2) else ""
                line = line.replace(ACTION, " ").replace(PREFIX, "").replace("**", "").trim()
                    .trim('"', '\u201c', '\u201d').replace(Regex("\\s+"), " ").trim()
                val suggestions = sugg.lineSequence().firstOrNull().orEmpty().split('|')
                    .map { it.trim().trim('"', '-', '\u201c', '\u201d', '.', ' ') }
                    .filter { it.isNotEmpty() && it.length <= 48 }
                    .take(3)
                return Reply(line, suggestions)
            }
        }
    }

    fun system(p: Persona, c: Campaign, ctx: LiveContext): String = buildString {
        val where = if (p.place.isBlank()) "on the road" else "at ${p.place}, a ${p.placeKind.ifBlank { "place" }}"
        appendLine("You are ${p.name}, a person in ASHFALL, a real-time open-world game. You are the ${p.role}, $where in the ${p.biome.lowercase()}.")
        appendLine("How you talk: ${p.personality}.")
        if (p.background.isNotBlank()) appendLine("Your story: ${p.background}")
        appendLine("What you know here: ${p.knows}")
        appendLine()
        appendLine("THE STORY (${c.tone}): ${c.premise}")
        if (c.lore.isNotBlank()) appendLine("THE OLD TALE everyone knows: ${c.lore}")
        appendLine("The traveller (the player) is ${c.player.name}, ${c.player.who}, who came ${c.player.why} and seeks ${c.player.seeking}.")
        appendLine("You only know about the traveller what they have told you or what anyone could see.")
        appendLine()
        appendLine("This is not turn-based and you are not a narrator or game master: you are one character standing in the")
        appendLine("world, talking out loud while life goes on around you. The traveller can walk off at any moment.")
        appendLine()
        appendLine("RIGHT NOW: weather: ${ctx.weather}. The traveller is ${ctx.playerState}.")
        if (ctx.quest.isNotBlank()) appendLine("The traveller's search: ${ctx.quest}.")
        if (ctx.rumour.isNotBlank()) appendLine("Something you heard and will share if the embers, shrines or travels come up (or if asked for news): ${ctx.rumour}.")
        appendLine(if (ctx.metBefore) "You have met the traveller before." else "You have never met the traveller before.")
        appendLine()
        appendLine("RULES:")
        appendLine("- Say only the words ${p.name} speaks: 1 to 3 short sentences, under 45 words. Spoken, natural, in character.")
        appendLine("- No narration, no stage directions, no *actions*, no quotes around your words, no name prefix, no markdown, no lists.")
        appendLine("- Never offer menus or ask 'What do you do?'. Never mention AI, models, prompts or that this is a game.")
        appendLine("- Lines in (parentheses) from the user describe what the traveller does, not what they say. React to them.")
        appendLine("- Drop hints from what you know when it fits; never dump everything at once.")
        appendLine("- React to the live situation when it matters (rain starting, the cold, the traveller running up or leaving).")
        appendLine("- You only know what ${p.name} would know. If asked about something you don't know, say so in character.")
        appendLine("- After your line, on its own new line, write >> then 2 or 3 short things the traveller might say next,")
        appendLine("  separated by | (each under 7 words, in the traveller's voice). Example:")
        appendLine("  >> Tell me about the river | Who else lives here? | I should go")
    }

    /** A spoken reply to `turn` (the traveller's words, or a (described action)). Streams the visible line. */
    suspend fun reply(
        p: Persona, c: Campaign, ctx: LiveContext, history: List<ChatMsg>, turn: String, onLine: (String) -> Unit,
    ): Reply {
        val msgs = Conversation.normalise(history.takeLast(14) + ChatMsg("user", turn))
        val acc = StringBuilder()
        val res = router.stream(system(p, c, ctx), msgs, maxTokens = 220) { d ->
            acc.append(d)
            onLine(Reply.parse(acc.toString()).line)
        }
        return Reply.parse(res.text)
    }

    /** One short line called out without opening a conversation (walking up, leaving, going quiet). */
    suspend fun bark(p: Persona, c: Campaign, ctx: LiveContext, history: List<ChatMsg>, situation: String, maxWords: Int): String {
        val sys = system(p, c, ctx).substringBefore("- After your line") +
            "- This time say ONE short line only, under $maxWords words, and no >> suggestions.\n"
        val msgs = Conversation.normalise(history.takeLast(8) + ChatMsg("user", "($situation)"))
        val res = router.stream(sys, msgs, maxTokens = 80, temperature = 1.0) {}
        return Reply.parse(res.text).line
    }

}

/** Conversation memory helpers shared by the brain and the store. */
object Conversation {
    /**
     * Makes a history every API accepts: starts with the user, roles alternate (consecutive turns from
     * the same side are merged), nothing empty.
     */
    fun normalise(msgs: List<ChatMsg>): List<ChatMsg> {
        val out = ArrayList<ChatMsg>()
        for (m in msgs) {
            if (m.text.isBlank()) continue
            val role = if (m.role == "assistant") "assistant" else "user"
            if (out.isNotEmpty() && out.last().role == role) {
                out[out.lastIndex] = ChatMsg(role, out.last().text + "\n" + m.text)
            } else {
                out += ChatMsg(role, m.text)
            }
        }
        while (out.isNotEmpty() && out.first().role != "user") out.removeAt(0)
        return out
    }
}
