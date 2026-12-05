package com.ashfall.game.talk

import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import com.ashfall.game.game.TalkTarget
import com.ashfall.game.llm.ChatMsg
import com.ashfall.game.llm.LlmRouter
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch

/**
 * Real-time conversations. Nothing here waits for the player: the world (and the engine) keep running,
 * you can walk while talking, people call out as you walk up, call after you if you walk off
 * mid-sentence, fill a long silence, and notice the rain starting. One request at a time per purpose;
 * a newer one cancels the older.
 *
 * Everyone is keyed by their stable person key, so whoever you talked to remembers you next time.
 */
class TalkController(
    private val scope: CoroutineScope,
    private val router: LlmRouter,
    private val store: CampaignStore,
) {
    private val brain = NpcBrain(router)
    val people = PeopleWriter(router, store)

    /** Greyed-out completion for the player's half-typed line. Sees only what's already been said
     *  aloud — never the GM's lore — so it can't put world truth in the player's mouth. */
    val ghost = GhostComposer(scope) { draft, hist -> router.complete(draft, hist) }

    var campaign: Campaign? by mutableStateOf(store.load())
        private set

    // ---- the open conversation (null = none)
    var persona: Persona? by mutableStateOf(null)
        private set
    var line by mutableStateOf("")                 // what they're saying (streams in)
        private set
    var you by mutableStateOf("")                  // what you last said
        private set
    var suggestions by mutableStateOf(listOf<String>())
        private set
    var thinking by mutableStateOf(false)
        private set
    var offlineHint by mutableStateOf(false)       // talking without an AI provider
        private set

    // ---- a line called out in passing: speaker to text, cleared after a few seconds
    var bark: Pair<String, String>? by mutableStateOf(null)
        private set

    // State, not a plain field: `open` is read by the UI, which used to notice the change only
    // because the whole game screen recomposed every frame.
    private var target: TalkTarget? by mutableStateOf(null)
    private var rumour = ""
    private var replyJob: Job? = null
    private var barkJob: Job? = null
    private var barkClear: Job? = null
    private var barkGeneration = 0
    private var lastActivity = 0L
    private var nudged = false
    private var wasRaining = false
    private val lastBarkAt = HashMap<String, Long>()
    private val lastDist = HashMap<String, Float>()

    val open: Boolean get() = target != null
    val talkingTo: String? get() = target?.key

    fun startCampaign(c: Campaign) {
        store.save(c)
        campaign = c
    }

    fun resetCampaign() {
        close()
        store.clear()
        campaign = null
    }

    /** The name to show for someone in reach (their written name once met, else their role). */
    fun nameFor(t: TalkTarget): String {
        val c = campaign ?: return ""
        return if (t.isKeeper()) c.keeper.name else store.person(t.key)?.name ?: t.role.replaceFirstChar { it.uppercase() }
    }

    /** Opens a conversation with whoever the engine says you're facing. */
    fun start(t: TalkTarget, ctx: LiveContext) {
        val c = campaign ?: return
        close()
        target = t
        rumour = ctx.rumour
        you = ""
        line = ""
        suggestions = emptyList()
        nudged = false
        wasRaining = ctx.weather != "clear"
        lastActivity = System.currentTimeMillis()
        bark = null
        val met = store.history(t.key).isNotEmpty()
        if (!router.hasProviders()) {
            val p = people.quick(c, t)
            persona = p
            offlineHint = true
            line = if (met) "You again. Good." else p.greeting
            if (ctx.rumour.isNotBlank()) line += " And listen: ${ctx.rumour}."
            suggestions = OFFLINE_CHOICES
            remember("(The traveller walks up to talk.)", line)
            return
        }
        offlineHint = false
        persona = people.quick(c, t)  // a name on the card straight away; the real one may follow
        thinking = true
        replyJob = scope.launch {
            val p = people.persona(c, t)
            if (target?.key != t.key) return@launch
            persona = p
            respond(ctx.copy(metBefore = met), if (met) "(The traveller walks up to talk again.)" else "(The traveller walks up to talk to you for the first time.)")
        }
    }

    /** You said something (typed or a tapped suggestion). */
    fun say(text: String, ctx: LiveContext) {
        val t = text.trim()
        if (t.isEmpty() || persona == null) return
        you = t
        lastActivity = System.currentTimeMillis()
        nudged = false
        if (offlineHint) { offlineReply(t); return }
        // by now the conversation is open, so you have met — `start()` owns the first-turn truth
        respond(ctx.copy(rumour = rumour, metBefore = true), t)
    }

    fun close() {
        barkGeneration++
        replyJob?.cancel()
        replyJob = null
        barkJob?.cancel()
        barkJob = null
        barkClear?.cancel()
        barkClear = null
        bark = null
        target = null
        persona = null
        thinking = false
        line = ""
        suggestions = emptyList()
        ghost.clear()
    }

    /**
     * Call a few times a second with the engine's nearest person (or the one you're talking to).
     * Returns true when the conversation ended because you walked away.
     */
    fun tick(nearby: TalkTarget?, ctx: LiveContext): Boolean {
        val c = campaign ?: return false
        val now = System.currentTimeMillis()
        val t = target
        val p = persona
        if (t != null && p != null) {
            if (nearby == null || (nearby.key == t.key && nearby.metres > 5.5f)) {
                // walked off mid-conversation: they call after you, and the chat ends
                val name = p.name
                close()
                if (nearby != null) callOut(c, nearby, ctx, "The traveller turns and walks away in the middle of the conversation", 10,
                    fallback = "Fine, go on then.", speaker = name)
                return true
            }
            val raining = ctx.weather != "clear"
            if (!thinking && router.hasProviders() && !offlineHint) {
                if (raining && !wasRaining) {
                    wasRaining = true
                    respond(ctx.copy(rumour = rumour, metBefore = true), if (ctx.weather.contains("snow")) "(Snow starts falling.)" else "(It starts to rain.)")
                } else if (!nudged && now - lastActivity > 25_000) {
                    nudged = true
                    respond(ctx.copy(rumour = rumour, metBefore = true), "(The traveller stands there quietly for a while, saying nothing.)")
                }
            }
            if (!raining) wasRaining = false
            return false
        }
        // greet people as you walk up to them (once a minute or so each)
        if (nearby != null) {
            val prev = lastDist[nearby.key] ?: 99f
            lastDist[nearby.key] = nearby.metres
            if (lastDist.size > 200) lastDist.clear()
            val approaching = nearby.metres < 12f && prev >= 12f
            if (approaching && now - (lastBarkAt[nearby.key] ?: 0L) > 50_000 && barkJob?.isActive != true) {
                lastBarkAt[nearby.key] = now
                val met = store.history(nearby.key).isNotEmpty()
                callOut(c, nearby, ctx.copy(metBefore = met),
                    "The traveller is walking up towards you, about ${nearby.metres.toInt()} metres away", 14,
                    fallback = if (met) "Back again?" else people.quick(c, nearby).greeting)
            }
        }
        return false
    }

    private fun respond(ctx: LiveContext, turn: String) {
        val c = campaign ?: return
        val p = persona ?: return
        val key = target?.key ?: return
        replyJob?.cancel()
        thinking = true
        suggestions = emptyList()
        replyJob = scope.launch {
            val history = store.history(key)
            try {
                val r = brain.reply(p, c, ctx, history, turn) { partial -> line = partial }
                line = r.line.ifBlank { "…" }
                suggestions = r.suggestions.ifEmpty { listOf("Tell me more", "Goodbye") }
                remember(turn, r.stored.ifBlank { r.line })
                // completion context: what's on the table right now, nothing deeper
                ghost.history = listOf(ChatMsg("assistant", line))
            } catch (e: kotlinx.coroutines.CancellationException) {
                throw e
            } catch (e: Exception) {
                // no provider answered: keep talking offline rather than freezing the conversation
                offlineHint = true
                line = "Sorry, my mind wandered. What were you saying?"
                suggestions = OFFLINE_CHOICES
            } finally {
                thinking = false
                lastActivity = System.currentTimeMillis()
            }
        }
    }

    private fun callOut(c: Campaign, who: TalkTarget, ctx: LiveContext, situation: String, words: Int,
                        fallback: String, speaker: String? = null) {
        barkJob?.cancel()
        val generation = ++barkGeneration
        barkJob = scope.launch {
            val p = if (router.hasProviders()) people.persona(c, who) else people.quick(c, who)
            if (generation != barkGeneration || campaign !== c) return@launch
            val text = if (router.hasProviders()) {
                try {
                    brain.bark(p, c, ctx, store.history(who.key), situation, words).takeIf { it.isNotBlank() } ?: fallback
                } catch (e: kotlinx.coroutines.CancellationException) {
                    throw e
                } catch (_: Exception) {
                    fallback
                }
            } else fallback
            if (generation != barkGeneration || campaign !== c || target?.key == who.key) return@launch
            showBark(speaker ?: p.name, text)
            appendHistory(who.key, "($situation.)", text)
        }
    }

    private fun showBark(name: String, text: String) {
        bark = name to text
        barkClear?.cancel()
        barkClear = scope.launch {
            delay(5500)
            bark = null
        }
    }

    private fun offlineReply(t: String) {
        val p = persona ?: return
        val lower = t.lowercase()
        line = when {
            "news" in lower || "rumour" in lower || "heard" in lower || "gossip" in lower ->
                rumour.ifBlank { "Nothing much, and what there is, you'd hear it where the carts stop." }
                    .replaceFirstChar { it.uppercase() } + "."
            "who" in lower -> "I'm ${p.name}. ${p.background}".trim()
            "believe" in lower || "true" in lower || "story" in lower || "tale" in lower ->
                p.beliefs.ifBlank { p.knows }.replaceFirstChar { it.uppercase() }
            "place" in lower || "where" in lower -> p.knows.replaceFirstChar { it.uppercase() }
            "bye" in lower || "go" in lower -> { close(); return }
            else -> "Hm. I'm not sure what you mean."
        }
        suggestions = OFFLINE_CHOICES
        remember(t, line)
    }

    private fun remember(turn: String, reply: String) = target?.key?.let { appendHistory(it, turn, reply) }

    private fun appendHistory(key: String, turn: String, reply: String) {
        if (reply.isBlank()) return
        store.saveHistory(key, store.history(key) + ChatMsg("user", turn) + ChatMsg("assistant", reply))
    }

    companion object {
        val OFFLINE_CHOICES = listOf("Who are you?", "What is this place?", "Heard any news?", "What do you believe?", "Goodbye")
    }
}
