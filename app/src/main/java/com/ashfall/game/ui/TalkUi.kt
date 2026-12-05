package com.ashfall.game.ui

import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.slideInVertically
import androidx.compose.animation.slideOutVertically
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicText
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.text.KeyboardActions
import androidx.compose.foundation.text.KeyboardOptions
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.shadow
import androidx.compose.ui.focus.onFocusChanged
import androidx.compose.ui.graphics.Shadow
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.text.input.ImeAction
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.ashfall.game.talk.TalkController

/**
 * The conversation card: who's talking, their line as it streams in, what you last said, reply
 * suggestions and a text field. It sits at the bottom right so the move pad on the left stays usable:
 * walking away is part of the conversation.
 */
@Composable
fun ChatPanel(talk: TalkController, onSend: (String) -> Unit, onLeave: () -> Unit, onTyping: (Boolean) -> Unit,
              modifier: Modifier = Modifier) {
    val p = talk.persona
    AnimatedVisibility(
        visible = p != null,
        enter = fadeIn(tween(200)) + slideInVertically(tween(240)) { it / 4 },
        exit = fadeOut(tween(160)) + slideOutVertically(tween(200)) { it / 4 },
        modifier = modifier,
    ) {
        val shape = Ash.card
        var input by remember { mutableStateOf("") }
        Column(
            Modifier
                .padding(end = 14.dp, bottom = 14.dp, start = 14.dp)
                .widthIn(max = 470.dp)
                .fillMaxWidth()
                .shadow(26.dp, shape)
                .clip(shape)
                .background(Ash.Panel)
                .border(1.dp, Ash.Hairline, shape)
                .padding(start = 18.dp, end = 18.dp, top = 14.dp, bottom = 14.dp),
        ) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                BasicText((p?.name ?: "").uppercase(), style = Ash.speaker, modifier = Modifier.weight(1f))
                if (talk.thinking) BasicText("…", style = Ash.chip)
                Spacer(Modifier.width(10.dp))
                BasicText(
                    "Leave",
                    style = Ash.chip.copy(color = Ash.Paper.copy(alpha = 0.7f)),
                    modifier = Modifier.clickable(onClick = onLeave).padding(4.dp),
                )
            }
            if (talk.you.isNotEmpty()) {
                Spacer(Modifier.height(8.dp))
                BasicText("“${talk.you}”", style = Ash.chip.copy(color = Ash.Muted))
            }
            Spacer(Modifier.height(8.dp))
            BasicText(
                talk.line.ifEmpty { if (talk.thinking) "…" else "" },
                style = Ash.dialogue,
            )
            if (talk.offlineHint) {
                Spacer(Modifier.height(8.dp))
                BasicText(
                    "Offline: set up an AI provider in the menu to talk freely.",
                    style = Ash.chip.copy(color = Ash.Accent.copy(alpha = 0.8f)),
                )
            }
            Spacer(Modifier.height(12.dp))
            Row(Modifier.horizontalScroll(rememberScrollState()), horizontalArrangement = Arrangement.spacedBy(7.dp)) {
                for (s in talk.suggestions) Chip(s) { onSend(s) }
            }
            Spacer(Modifier.height(10.dp))
            Row(verticalAlignment = Alignment.CenterVertically) {
                val send = {
                    if (input.isNotBlank()) onSend(input)
                    input = ""
                    talk.ghost.onInput("")
                }
                Box(
                    Modifier.weight(1f)
                        .clip(Ash.field)
                        .background(Ash.PanelHigher)
                        .border(1.dp, Ash.Hairline, Ash.field)
                        .padding(horizontal = 13.dp, vertical = 10.dp),
                ) {
                    if (input.isEmpty()) BasicText("Say something…", style = Ash.choice.copy(color = Ash.Faint))
                    BasicTextField(
                        input, { input = it; talk.ghost.onInput(it) },
                        textStyle = Ash.choice,
                        cursorBrush = SolidColor(Ash.Accent),
                        singleLine = true,
                        keyboardOptions = KeyboardOptions(imeAction = ImeAction.Send),
                        keyboardActions = KeyboardActions(onSend = { send() }),
                        modifier = Modifier.fillMaxWidth().onFocusChanged { onTyping(it.isFocused) },
                    )
                    // the ghost: the player's line in invisible ink, the offered continuation in grey.
                    // A tap on the grey takes it; every other tap falls through to the field.
                    GhostOverlay(input, talk.ghost.ghost, Ash.choice, 1) { input = talk.ghost.accept() }
                }
                Spacer(Modifier.width(8.dp))
                Chip("Say", accent = true) { send() }
            }
        }
    }
}

/** A line someone calls out as you pass: a subtitle, no panel, nothing to answer. */
@Composable
fun BarkSubtitle(bark: Pair<String, String>?, modifier: Modifier = Modifier) {
    val last = remember { arrayOfNulls<Pair<String, String>>(1) }
    if (bark != null) last[0] = bark
    AnimatedVisibility(bark != null, enter = fadeIn(tween(250)), exit = fadeOut(tween(600)), modifier = modifier) {
        val b = last[0] ?: return@AnimatedVisibility
        Column(
            Modifier.widthIn(max = 520.dp).clip(RoundedCornerShape(16.dp))
                .background(Ash.Glass)
                .padding(horizontal = 16.dp, vertical = 10.dp),
            horizontalAlignment = Alignment.CenterHorizontally,
        ) {
            BasicText(b.first.uppercase(), style = Ash.speaker)
            Spacer(Modifier.height(4.dp))
            BasicText(
                b.second,
                style = Ash.dialogue.copy(fontSize = 15.sp, lineHeight = 22.sp, textAlign = TextAlign.Center,
                    shadow = Shadow(Ash.Shadow, blurRadius = 6f)),
            )
        }
    }
}
