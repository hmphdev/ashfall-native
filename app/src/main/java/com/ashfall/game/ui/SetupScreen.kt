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
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.text.BasicText
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.foundation.verticalScroll
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateMapOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.focus.onFocusChanged
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.ashfall.game.talk.Campaign
import com.ashfall.game.talk.CampaignWriter
import com.ashfall.game.talk.Setup
import kotlinx.coroutines.launch

/**
 * The starting game, shown whenever there's no campaign: five short questions over the live world,
 * then the story is written and introduced. Every question can be skipped ("Surprise me").
 *
 * One question at a time, big, with a progress row of dots; the suggestions are pills you can tap
 * instead of typing. Nothing else on screen competes with the question.
 */
@OptIn(ExperimentalLayoutApi::class)
@Composable
fun SetupScreen(writer: CampaignWriter, aiReady: Boolean, onOpenAi: () -> Unit, onTyping: (Boolean) -> Unit,
                onDone: (Campaign) -> Unit) {
    val answers = remember { mutableStateMapOf<String, String>() }
    var step by remember { mutableIntStateOf(0) }
    var writing by remember { mutableStateOf<String?>(null) }
    var result by remember { mutableStateOf<Campaign?>(null) }
    val scope = rememberCoroutineScope()

    fun answer(text: String) {
        val q = Setup.questions[step]
        answers[q.key] = text.trim()
        if (step < Setup.questions.lastIndex) {
            step++
        } else {
            writing = "Writing your story…"
            scope.launch {
                result = writer.write(answers.toMap()) { writing = it }
                writing = null
            }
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
            val stage = when {
                result != null -> -2
                writing != null -> -1
                else -> step
            }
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
                    else -> Question(s, aiReady, onOpenAi, onTyping, ::answer)
                }
            }
        }
    }
}

@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun Question(index: Int, aiReady: Boolean, onOpenAi: () -> Unit, onTyping: (Boolean) -> Unit, onAnswer: (String) -> Unit) {
    val q = Setup.questions[index]
    var text by remember(index) { mutableStateOf("") }
    Column {
        Row(verticalAlignment = Alignment.CenterVertically) {
            BasicText("A new story", style = Ash.section, modifier = Modifier.weight(1f))
            for (i in Setup.questions.indices) {
                Box(
                    Modifier.padding(start = 5.dp).size(6.dp)
                        .background(if (i <= index) Ash.Accent else Ash.Paper.copy(alpha = 0.2f), CircleShape),
                )
            }
        }
        Spacer(Modifier.height(16.dp))
        BasicText(q.ask, style = Ash.title)
        Spacer(Modifier.height(16.dp))
        Box(
            Modifier.fillMaxWidth().clip(Ash.field)
                .background(Ash.PanelHigher)
                .border(1.dp, Ash.Hairline, Ash.field)
                .padding(horizontal = 14.dp, vertical = 12.dp),
        ) {
            if (text.isEmpty()) BasicText("Type, or pick one below", style = Ash.choice.copy(color = Ash.Faint))
            BasicTextField(
                text, { text = it }, textStyle = Ash.choice, cursorBrush = SolidColor(Ash.Accent),
                singleLine = true,
                keyboardOptions = KeyboardOptions(imeAction = ImeAction.Next),
                keyboardActions = KeyboardActions(onNext = { onAnswer(text) }),
                modifier = Modifier.fillMaxWidth().onFocusChanged { onTyping(it.isFocused) },
            )
        }
        Spacer(Modifier.height(14.dp))
        FlowRow(horizontalArrangement = Arrangement.spacedBy(7.dp), verticalArrangement = Arrangement.spacedBy(7.dp)) {
            for (s in q.suggestions) Chip(s) { onAnswer(s) }
            if (text.isNotBlank()) Chip("Next", accent = true) { onAnswer(text) }
        }
        if (index == 0 && !aiReady) {
            Spacer(Modifier.height(18.dp))
            BasicText(
                "No AI provider set up: people will use simple offline lines. Set one up ›",
                style = Ash.chip.copy(color = Ash.Accent.copy(alpha = 0.85f)),
                modifier = Modifier.clickable(onClick = onOpenAi),
            )
        }
    }
}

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
