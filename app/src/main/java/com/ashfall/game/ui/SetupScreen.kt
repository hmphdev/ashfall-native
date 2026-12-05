package com.ashfall.game.ui

import androidx.compose.animation.AnimatedContent
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.togetherWith
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
import androidx.compose.foundation.layout.FlowRow
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.text.BasicText
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.verticalScroll
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.focus.onFocusChanged
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.unit.dp
import com.ashfall.game.talk.Campaign
import com.ashfall.game.talk.CampaignWriter
import com.ashfall.game.talk.GhostComposer
import com.ashfall.game.talk.WorldFacts
import com.ashfall.game.NativeEngine
import kotlinx.coroutines.launch

/**
 * The starting game, shown whenever there's no campaign: one freeform brief over the live world,
 * then the story is written and introduced. The brief is optional — an empty box (or Randomize)
 * gets a fully random world. The examples below teach the form, not the content: tapping one
 * just fills the box, and everything stays editable.
 */
@OptIn(ExperimentalLayoutApi::class)
@Composable
fun SetupScreen(writer: CampaignWriter, ghost: GhostComposer?, aiReady: Boolean, onOpenAi: () -> Unit, onTyping: (Boolean) -> Unit,
                onDone: (Campaign) -> Unit) {
    var brief by remember { mutableStateOf("") }
    var writing by remember { mutableStateOf<String?>(null) }
    var result by remember { mutableStateOf<Campaign?>(null) }
    val scope = rememberCoroutineScope()
    val facts = remember { WorldFacts.parse(NativeEngine.worldFacts()) }

    fun write(text: String) {
        writing = "Writing your story…"
        scope.launch {
            result = writer.write(text, facts) { writing = it }
            writing = null
        }
    }

    Box(Modifier.fillMaxSize().background(Ash.Scrim).imePadding(), contentAlignment = Alignment.Center) {
        Column(
            Modifier.padding(20.dp).widthIn(max = 540.dp).fillMaxWidth()
                .clip(Ash.sheet)
                .background(Ash.Panel)
                .border(1.dp, Ash.Hairline, Ash.sheet)
                .verticalScroll(rememberScrollState())
                .padding(horizontal = 24.dp, vertical = 22.dp),
        ) {
            val stage = if (result != null) -2 else if (writing != null) -1 else 0
            AnimatedContent(stage, transitionSpec = { fadeIn(tween(220)) togetherWith fadeOut(tween(160)) }, label = "setup") { s ->
                when {
                    s == -2 -> Intro(result!!) { onDone(result!!) }
                    s == -1 -> Column {
                        Row(verticalAlignment = Alignment.CenterVertically) {
                            Spinner(size = 18.dp)
                            Spacer(Modifier.width(12.dp))
                            BasicText(writing ?: "", style = Ash.dialogue)
                        }
                    }
                    else -> Brief(brief, { brief = it }, ghost, { write(brief) }, { write("") }, aiReady, onOpenAi, onTyping)
                }
            }
        }
    }
}

@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun Brief(text: String, onText: (String) -> Unit, ghost: GhostComposer?, onWrite: () -> Unit, onRandom: () -> Unit,
                  aiReady: Boolean, onOpenAi: () -> Unit, onTyping: (Boolean) -> Unit) {
    Column {
        BasicText("A new story", style = Ash.section)
        Spacer(Modifier.height(16.dp))
        BasicText("What do you want?", style = Ash.title)
        Spacer(Modifier.height(10.dp))
        BasicText(
            "Write yourself into it however you like: who you are, what you're after, how it should feel. " +
                "A line or a page, in your own words — the storyteller builds the world around it. " +
                "Leave it blank and the world chooses for you.",
            style = Ash.dialogue.copy(color = Ash.Faint),
        )
        Spacer(Modifier.height(16.dp))
        Box(
            Modifier.fillMaxWidth().clip(Ash.field)
                .background(Ash.PanelHigher)
                .border(1.dp, Ash.Hairline, Ash.field)
                .padding(horizontal = 14.dp, vertical = 12.dp)
                .height(96.dp),
        ) {
            if (text.isEmpty()) BasicText(
                "e.g. A retired soldier looking for the daughter she gave up…",
                style = Ash.choice.copy(color = Ash.Faint),
            )
            BasicTextField(
                text, {
                    onText(it)
                    ghost?.onInput(it)
                }, textStyle = Ash.choice, cursorBrush = SolidColor(Ash.Accent),
                modifier = Modifier.fillMaxWidth().onFocusChanged { onTyping(it.isFocused) },
            )
            // the greyed-out wish the player might be writing; a tap on the grey takes it
            ghost?.let { GhostOverlay(text, it.ghost, Ash.choice, 6) { onText(it.accept()) } }
        }
        Spacer(Modifier.height(14.dp))
        BasicText("For instance", style = Ash.chip.copy(color = Ash.Faint))
        Spacer(Modifier.height(8.dp))
        FlowRow(horizontalArrangement = Arrangement.spacedBy(7.dp), verticalArrangement = Arrangement.spacedBy(7.dp)) {
            for (e in EXAMPLES) Chip(e) { onText(e) }
        }
        Spacer(Modifier.height(20.dp))
        Row {
            Spacer(Modifier.weight(1f))
            if (text.isNotBlank()) Chip("Start over", onClick = { onText(""); ghost?.clear() })
            Chip("Randomize", onClick = onRandom)
            Spacer(Modifier.width(7.dp))
            Chip("Write my story", accent = true, onClick = onWrite)
        }
        if (!aiReady) {
            Spacer(Modifier.height(18.dp))
            BasicText(
                "No AI provider set up: people will use simple offline lines. Set one up ›",
                style = Ash.chip.copy(color = Ash.Accent.copy(alpha = 0.85f)),
                modifier = Modifier.clickable(onClick = onOpenAi),
            )
        }
    }
}

/** Short example briefs, varied on purpose: identity, motive, mood, and want — none of them a
 *  questionnaire. Tapping one only fills the box; the player edits from there. */
private val EXAMPLES = listOf(
    "A retired soldier looking for the daughter she gave up",
    "Something cozy: a quiet village and small troubles",
    "A fisherwoman who thinks the sea talks back",
    "Dark and hungry — a winter that never ended",
    "An outsider chasing a debt across the whole map",
)

@Composable
private fun Intro(c: Campaign, onBegin: () -> Unit) {
    Column {
        BasicText(c.title.uppercase(), style = Ash.title)
        if (c.tone.isNotBlank()) {
            Spacer(Modifier.height(6.dp))
            BasicText(c.tone, style = Ash.chip.copy(color = Ash.Accent))
        }
        Spacer(Modifier.height(16.dp))
        BasicText(c.premise, style = Ash.dialogue)
        Spacer(Modifier.height(12.dp))
        BasicText("You are ${c.player.name}, ${c.player.who}.", style = Ash.chip)
        Spacer(Modifier.height(22.dp))
        Row {
            Spacer(Modifier.weight(1f))
            Chip("Begin", accent = true, onClick = onBegin)
            Spacer(Modifier.width(2.dp))
        }
    }
}
