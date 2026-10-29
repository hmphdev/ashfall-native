package com.ashfall.game.talk

import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import com.ashfall.game.Biome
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
 * Memory is per person (mesh), so someone met in the village remembers you out on the plains.
 */
class TalkController(
    private val scope: CoroutineScope,
    private val router: LlmRouter,
    private val store: CampaignStore,
) {
    private val brain = NpcBrain(router)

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

    private var mesh = ""
    private var biome = Biome.PLAINS
    private var replyJob: Job? = null
    private var barkJob: Job? = null
    private var barkClear: Job? = null
    private var lastActivity = 0L
    private var nudged = false
    private var wasRaining = false
    private val lastBarkAt = HashMap<String, Long>()
    private var lastDist = HashMap<String, Float>()

    val open: Boolean get() = persona != null

    fun startCampaign(c: Campaign) {
        store.save(c)
        campaign = c
    }

    fun resetCampaign() {
        close()
        store.clear()
        campaign = null
    }

    /** Opens a conversation with whoever the engine says you're facing. */
    fun start(b: Biome, meshName: String, ctx: LiveContext) {
        val c = campaign ?: return
        close()
        mesh = meshName
        biome = b
        val p = c.persona(b, meshName)
        persona = p
        you = ""
        line = ""
        suggestions = emptyList()
        nudged = false
        wasRaining = ctx.weather != "clear"
        lastActivity = System.currentTimeMillis()
        bark = null
        val met = store.history(meshName).isNotEmpty()
        if (!router.hasProviders()) {
            offlineHint = true
            line = if (met) "You again. Good." else p.greeting
            suggestions = OFFLINE_CHOICES
            remember("(The traveller walks up to talk.)", line)
            return
        }
        offlineHint = false
        respond(ctx.copy(metBefore = met), if (met) "(The traveller walks up to talk again.)" else "(The traveller walks up to talk to you for the first time.)")
    }

    /** You said something (typed or a tapped suggestion). */
    fun say(text: String, ctx: LiveContext) {
        val t = text.trim()
        if (t.isEmpty() || persona == null) return
        you = t
        lastActivity = System.currentTimeMillis()
        nudged = false
        if (offlineHint) { offlineReply(t); return }
        respond(ctx, t)
    }

    fun close() {
        replyJob?.cancel()
        replyJob = null
        persona = null
        thinking = false
        line = ""
        suggestions = emptyList()
    }

    /**
     * Call a few times a second. `nearby` is the engine's "mesh|metres" for the nearest person (or the
     * one you're talking to). Returns true when the conversation ended because you walked away.
     */
    fun tick(b: Biome, nearby: String, ctx: LiveContext): Boolean {
        val c = campaign ?: return false
        val now = System.currentTimeMillis()
        val (who, dist) = parseNearby(nearby) ?: (null to 99f)
        val p = persona
        if (p != null) {
            if (who == mesh && dist > 5.5f) {
                // walked off mid-conversation: they call after you, and the chat ends
                val name = p.name
                close()
                callOut(c, b, mesh, ctx, "The traveller turns and walks away in the middle of the conversation", 10,
                    fallback = "Fine, go on then.", speaker = name)
                return true
            }
            val raining = ctx.weather != "clear"
            if (!thinking && router.hasProviders() && !offlineHint) {
                if (raining && !wasRaining) {
                    wasRaining = true
                    respond(ctx, if (ctx.weather.contains("snow")) "(Snow starts falling.)" else "(It starts to rain.)")
                } else if (!nudged && now - lastActivity > 25_000) {
                    nudged = true
                    respond(ctx, "(The traveller stands there quietly for a while, saying nothing.)")
                }
            }
            if (!raining) wasRaining = false
            return false
        }
        // greet people as you walk up to them (once every couple of minutes each)
        if (who != null) {
            val prev = lastDist[who] ?: 99f
            lastDist[who] = dist
            val approaching = dist < 9f && prev >= 9f
            if (approaching && now - (lastBarkAt[who] ?: 0L) > 120_000 && barkJob?.isActive != true) {
                lastBarkAt[who] = now
                val met = store.history(who).isNotEmpty()
                val greet = c.persona(b, who).greeting
                callOut(c, b, who, ctx.copy(metBefore = met),
                    "The traveller is walking up towards you, about ${dist.toInt()} metres away", 14,
                    fallback = if (met) "Back again?" else greet)
            }
        }
        return false
    }

    private fun respond(ctx: LiveContext, turn: String) {
        val c = campaign ?: return
        val p = persona ?: return
        replyJob?.cancel()
        thinking = true
        suggestions = emptyList()
        replyJob = scope.launch {
            val history = store.history(mesh)
            try {
                val r = brain.reply(p, c, ctx, history, turn) { partial -> line = partial }
                line = r.line.ifBlank { "…" }
                suggestions = r.suggestions.ifEmpty { listOf("Tell me more", "Goodbye") }
                remember(turn, r.line)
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

    private fun callOut(c: Campaign, b: Biome, who: String, ctx: LiveContext, situation: String, words: Int,
                        fallback: String, speaker: String? = null) {
        val p = c.persona(b, who)
        val name = speaker ?: p.name
        barkJob?.cancel()
        barkJob = scope.launch {
            val text = if (router.hasProviders()) {
                runCatching { brain.bark(p, c, ctx, store.history(who), situation, words) }.getOrNull()
                    ?.takeIf { it.isNotBlank() } ?: fallback
            } else fallback
            if (persona != null && who == mesh) return@launch  // you started talking to them meanwhile
            showBark(name, text)
            appendHistory(who, "($situation.)", text)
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
            "who" in lower -> "I'm ${p.name}. ${p.background}".trim()
            "place" in lower || "where" in lower -> p.knows
            "bye" in lower || "go" in lower -> { close(); return }
            else -> "Hm. I'm not sure what you mean."
        }
        suggestions = OFFLINE_CHOICES
        remember(t, line)
    }

    private fun remember(turn: String, reply: String) = appendHistory(mesh, turn, reply)

    private fun appendHistory(who: String, turn: String, reply: String) {
        if (reply.isBlank()) return
        store.saveHistory(who, store.history(who) + ChatMsg("user", turn) + ChatMsg("assistant", reply))
    }

    companion object {
        val OFFLINE_CHOICES = listOf("Who are you?", "What is this place?", "Goodbye")

        fun parseNearby(s: String): Pair<String, Float>? {
            val bar = s.indexOf('|')
            if (bar <= 0) return null
            val d = s.substring(bar + 1).toFloatOrNull() ?: return null
            return s.substring(0, bar) to d
        }
    }
}
