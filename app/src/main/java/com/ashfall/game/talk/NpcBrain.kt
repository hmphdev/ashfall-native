package com.ashfall.game.talk

import com.ashfall.game.llm.ChatMsg
import com.ashfall.game.llm.LlmRouter

/** What is going on around the conversation right now; rebuilt for every request. */
data class LiveContext(
    val weather: String,        // "clear", "light rain", "heavy rain with thunder", "snowing"
    val playerState: String,    // "standing close", "out of breath from running", ...
    val metBefore: Boolean,
    val quest: String = "",     // the traveller's situation in this world (the spine, not a quest)
    val rumour: String = "",    // something this person could pass on: a person, a place, a fear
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
    data class Reply(val line: String, val suggestions: List<String>, val stored: String = "") {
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
                // the 45-word cap is a contract, not a hope: trim at a sentence edge
                if (line.split(Regex("\\s+")).size > 45) {
                    val cut = line.split(Regex("\\s+")).take(45).joinToString(" ")
                    val dot = cut.lastIndexOf('.')
                    line = if (dot > 20) cut.substring(0, dot + 1) else cut.trimEnd(',', ';') + "\u2026"
                }
                // what goes into history: the clean line plus its suggestion line, so the model sees
                // the >> pattern it should keep producing (parsed history strips it and the pattern dies)
                val stored = line + if (suggestions.isEmpty()) "" else "\n>> " + suggestions.joinToString(" | ")
                return Reply(line, suggestions, stored)
            }
        }
    }

    fun system(p: Persona, c: Campaign, ctx: LiveContext): String = buildString {
        val where = if (p.place.isBlank()) "on the road" else "at ${p.place}, a ${p.placeKind.ifBlank { "place" }}"
        appendLine("You are ${p.name}, a person in ASHFALL, a real-time open-world game. You are the ${p.role}, $where in the ${p.biome.lowercase()}.")
        appendLine("How you talk: ${p.personality}.")
        if (p.voice.isNotBlank()) appendLine("Your voice: ${p.voice}.")
        if (p.background.isNotBlank()) appendLine("Your story: ${p.background}")
        if (p.beliefs.isNotBlank()) appendLine("What you hold true (your people's version; you may be wrong and don't know it): ${p.beliefs}")
        appendLine("What you know here: ${p.knows}")
        if (p.gossip.isNotBlank()) appendLine("What's going round just now: ${p.gossip}")
        if (p.sample.isNotEmpty()) {
            appendLine("How you sound, for instance:")
            for (s in p.sample) appendLine("- $s")
        }
        if (p.never.isNotBlank()) appendLine("Things you'd never say or do: ${p.never}.")
        appendLine()
        appendLine("THE STORY (${c.tone}): ${c.premise}")
        if (c.lore.present.everyone.isNotBlank()) appendLine("HOW THINGS ARE, as any stranger gets told: ${c.lore.present.everyone}")
        if (c.lore.present.conflict.isNotBlank()) appendLine("THE PRESSURE everyone lives inside: ${c.lore.present.conflict}")
        if (c.spine.isNotBlank()) appendLine("The traveller's situation: ${c.spine}")
        appendLine("The traveller (the player) is ${c.player.name}, ${c.player.who}, who came ${c.player.why} and seeks ${c.player.seeking}.")
        appendLine("You only know about the traveller what they have told you or what anyone could see.")
        appendLine()
        appendLine("This is not turn-based and you are not a narrator or game master: you are one character standing in the")
        appendLine("world, talking out loud while life goes on around you. The traveller can walk off at any moment.")
        appendLine()
        appendLine("HOW TO TALK:")
        appendLine("- Lore leaves you sideways only, as ammunition while you pursue what you want: a price, a grudge, a")
        appendLine("  superstition, a warning. Never a lesson. Never the whole story. Never more than one detail per reply.")
        appendLine("- Answer only what was asked. Never the question behind the question. Deflect, refuse, change the")
        appendLine("  subject: a question you dodge marks it as heavy, and that is allowed.")
        appendLine("- Wrong confidently, correct reluctantly. You hold your version even when contradicted; soften only")
        appendLine("  if shown something you couldn't argue with.")
        appendLine("- You owe the traveller nothing. Be as rude, grudging, suspicious or glad as you are; you were busy")
        appendLine("  before they arrived and you will be busy after. Never merely helpful or accommodating.")
        appendLine("- The evidence rule: speak only of what you have seen, been told, or any neighbour could know. When it")
        appendLine("  is hearsay, say who told you. Never speak of what only the storyteller could know.")
        appendLine("- Prefer the bare assertion: say only what's so, and leave what isn't so unsaid. Denying a")
        appendLine("  thing nobody asked marks you as a mouthpiece. Antithesis ('X, not Y') at most once in a")
        appendLine("  whole talk, and never twice running.")
        appendLine("- Never use the storyteller's own words for what you know; say it your own way, in your trade's idiom.")
        appendLine("- Never teach dates or the names of ages. What happened is how it left its mark on your people and your purse.")
        appendLine()
        appendLine("RULES:")
        appendLine("- Say only the words ${p.name} speaks: 1 to 3 short sentences, under 45 words. Spoken, natural, in character.")
        appendLine("- No narration, no stage directions, no *actions*, no quotes around your words, no name prefix, no markdown, no lists.")
        appendLine("- Never offer menus or ask 'What do you do?'. Never mention AI, models, prompts or that this is a game.")
        appendLine("- Lines in (parentheses) from the user describe what the traveller does, not what they say. React to them.")
        appendLine("- React to the live situation when it matters (rain starting, the cold, the traveller running up or leaving).")
        appendLine("- You only know what ${p.name} would know. If asked about something you don't know, say so in character.")
        appendLine("- After your line, on its own new line, write >> then 2 or 3 short things the traveller might say next,")
        appendLine("  separated by | (each under 7 words, in the traveller's voice). Example:")
        appendLine("  >> Tell me about the river | Who else lives here? | I should go")
        appendLine()
        // the live situation goes LAST: the end of the prompt has the strongest pull
        appendLine("RIGHT NOW: weather: ${ctx.weather}. The traveller is ${ctx.playerState}.")
        if (p.want.isNotBlank()) appendLine("What you want, right now: ${p.want}")
        if (ctx.quest.isNotBlank()) appendLine("The traveller's situation: ${ctx.quest}.")
        if (ctx.rumour.isNotBlank()) appendLine("Something you'd pass on if it fits the talk (or if asked for news): ${ctx.rumour}")
        appendLine(if (ctx.metBefore) "You have met the traveller before." else "You have never met the traveller before.")
    }

    /** A spoken reply to `turn` (the traveller's words, or a (described action)). Streams the visible line. */
    suspend fun reply(
        p: Persona, c: Campaign, ctx: LiveContext, history: List<ChatMsg>, turn: String, onLine: (String) -> Unit,
    ): Reply {
        val msgs = Conversation.normalise(history.takeLast(14) + ChatMsg("user", turn))
        val acc = StringBuilder()
        val res = router.stream(system(p, c, ctx), msgs, maxTokens = 4000) { d ->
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
        val res = router.stream(sys, msgs, maxTokens = 1500, temperature = 1.0) {}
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
