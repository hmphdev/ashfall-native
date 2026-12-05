package com.ashfall.game.talk

import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue
import com.ashfall.game.llm.ChatMsg
import kotlinx.coroutines.CancellationException
import kotlinx.coroutines.CoroutineScope
import kotlinx.coroutines.Job
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch

/**
 * Ghost text for the talk input: like code completion, the player's half-finished line gets a
 * greyed-out continuation — a thinking helper, not an answer machine. It shows up when human
 * cadence says the player is thinking: typing, then a pause. Typing the suggestion's own next
 * characters consumes it (Copilot-style); typing anything else drops it.
 * A tap on the grey text accepts the whole thing.
 *
 * Deliberately separate from the NPC brain: a small, fast model completes the PLAYER's line
 * from what's already been said aloud — it never sees the GM's lore, so it cannot leak world
 * truth into the player's mouth, and the player stays the author of their words (accepting is
 * one tap, ignoring is free).
 */
class GhostComposer(
    private val scope: CoroutineScope,
    /** Cheap completion call: (half-typed line, context so far) -> offered continuation, or null. */
    private val complete: suspend (String, List<ChatMsg>) -> String?,
) {
    /** The greyed-out continuation on offer. */
    var ghost by mutableStateOf("")
        private set

    /** What the completion is allowed to know: the lines already said aloud, nothing deeper. */
    var history: List<ChatMsg> = emptyList()

    private var job: Job? = null
    private var lastInput = ""
    private var lastKeystrokeAt = 0L

    /** Call on every input change with the whole current text. */
    fun onInput(input: String) {
        if (input == lastInput) return
        val prev = lastInput
        lastInput = input
        job?.cancel()

        // typing over the ghost: consume its own characters, drop it on anything else
        if (ghost.isNotEmpty()) {
            val typed = if (input.length > prev.length && input.startsWith(prev)) input.substring(prev.length) else null
            ghost = when {
                typed != null && ghost.startsWith(typed) -> ghost.substring(typed.length)
                else -> ""
            }
        }

        val now = System.currentTimeMillis()
        if (input.isBlank() || input.length < MIN_CHARS) {
            ghost = ""
            return
        }
        lastKeystrokeAt = now
        job = scope.launch {
            delay(PAUSE_MS)
            if (lastInput != input) return@launch            // they kept typing: not a pause yet
            val raw = try {
                complete(input, history)
            } catch (e: CancellationException) {
                throw e
            } catch (e: Exception) {
                null
            } ?: return@launch
            if (lastInput != input) return@launch          // answered into a moving cursor: stale
            var s = clean(raw)
            // a model that echoes a line already said is offering nothing: drop it
            if (s.isNotEmpty() && history.any { h ->
                s.equals(h.text.trim(), ignoreCase = true) ||
                    (s.length >= 20 && h.text.contains(s, ignoreCase = true))
            }) s = ""
            // the ghost is appended to the input as typed: keep word spacing honest
            if (s.isNotEmpty() && input.last().isLetterOrDigit() && s.first().isLetterOrDigit()) s = " $s"
            if (s.isNotEmpty() && (ghost.isEmpty() || s.startsWith(ghost))) ghost = s
        }
    }

    /** What the input becomes when the ghost is accepted. Also updates this composer's notion of
     *  the input, so the next keystroke diff stays honest. */
    fun accept(): String {
        val full = if (ghost.isEmpty()) lastInput else lastInput + ghost
        onInput(full)  // consumes the ghost exactly as if the player had typed it out
        return full
    }

    fun clear() {
        job?.cancel()
        job = null
        ghost = ""
        lastInput = ""
        lastKeystrokeAt = 0
    }

    /** A model's reply is not a line yet: no quotes, no meta-talk about the task, first clause,
     *  and short - a nudge, not a sentence. */
    private fun clean(raw: String): String {
        var s = raw.trim().trim('"', '“', '”', '\'', '-', '*', ' ').trim()
        s = s.lineSequence().firstOrNull { it.isNotBlank() } ?: ""
        if (s.isEmpty()) return ""
        // leaked deliberation ("need output only continuation...") is never a player's words
        if (META.any { s.contains(it, ignoreCase = true) }) return ""
        val end = s.indexOfAny(charArrayOf('.', '?', '!'))
        if (end != -1 && end <= MAX_LEN) return s.substring(0, end + 1).trim()
        val comma = s.indexOf(',')
        if (comma in 8..MAX_LEN) return s.substring(0, comma).trim()
        if (s.length > MAX_LEN) {
            val cut = s.lastIndexOf(' ', MAX_LEN)
            if (cut > 0) s = s.substring(0, cut)
        }
        return s.trim()
    }

    companion object {
        private const val PAUSE_MS = 600L   // stopped typing mid-thought = the moment to offer help
        private const val MIN_CHARS = 3     // no completions for "th…"
        private const val MAX_LEN = 64      // a nudge, not a sentence

        /** Phrases a player never says; if the model talks about the task, it is not a line. */
        private val META = arrayOf(
            "continuation", "half-typed", "half-written", "the player", "the user", "output only",
            "no quotes", "mid-sentence", "newline", "instruction", "the prompt", "final only",
        )
    }
}
