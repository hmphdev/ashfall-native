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
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsPressedAsState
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
import androidx.compose.ui.draw.shadow
import androidx.compose.ui.focus.onFocusChanged
import androidx.compose.ui.graphics.Color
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
        val shape = RoundedCornerShape(6.dp)
        var input by remember { mutableStateOf("") }
        Column(
            Modifier
                .padding(end = 14.dp, bottom = 14.dp, start = 14.dp)
                .widthIn(max = 470.dp)
                .fillMaxWidth()
                .shadow(24.dp, shape)
                .background(Ash.Panel, shape)
                .border(1.dp, Ash.Accent.copy(alpha = 0.28f), shape)
                .padding(start = 18.dp, end = 18.dp, top = 14.dp, bottom = 12.dp),
        ) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                BasicText((p?.name ?: "").uppercase(), style = Ash.speaker, modifier = Modifier.weight(1f))
                if (talk.thinking) BasicText("…", style = Ash.speaker.copy(color = Ash.Muted))
                Spacer(Modifier.width(10.dp))
                BasicText("LEAVE", style = Ash.chip.copy(color = Ash.Paper.copy(alpha = 0.6f)),
                    modifier = Modifier.clickable(onClick = onLeave).padding(4.dp))
            }
            if (talk.you.isNotEmpty()) {
                Spacer(Modifier.height(6.dp))
                BasicText("“${talk.you}”", style = Ash.chip.copy(color = Ash.Muted, fontSize = 12.sp))
            }
            Spacer(Modifier.height(7.dp))
            BasicText(talk.line.ifEmpty { if (talk.thinking) "…" else "" }, style = Ash.dialogue.copy(fontSize = 16.sp, lineHeight = 23.sp))
            if (talk.offlineHint) {
                Spacer(Modifier.height(6.dp))
                BasicText("Offline: set up an AI provider in the menu to talk freely.",
                    style = Ash.chip.copy(color = Ash.Accent.copy(alpha = 0.7f)))
            }
            Spacer(Modifier.height(10.dp))
            Row(Modifier.horizontalScroll(rememberScrollState()), horizontalArrangement = Arrangement.spacedBy(7.dp)) {
                for (s in talk.suggestions) Chip(s) { onSend(s) }
            }
            Spacer(Modifier.height(9.dp))
            Row(verticalAlignment = Alignment.CenterVertically) {
                val send = {
                    if (input.isNotBlank()) onSend(input)
                    input = ""
                }
                Box(
                    Modifier.weight(1f)
                        .background(Ash.Paper.copy(alpha = 0.06f), RoundedCornerShape(3.dp))
                        .border(1.dp, Ash.Paper.copy(alpha = 0.14f), RoundedCornerShape(3.dp))
                        .padding(horizontal = 10.dp, vertical = 9.dp),
                ) {
                    if (input.isEmpty()) BasicText("Say something…", style = Ash.choice.copy(color = Ash.Muted))
                    BasicTextField(
                        input, { input = it },
                        textStyle = Ash.choice,
                        cursorBrush = SolidColor(Ash.Accent),
                        singleLine = true,
                        keyboardOptions = KeyboardOptions(imeAction = ImeAction.Send),
                        keyboardActions = KeyboardActions(onSend = { send() }),
                        modifier = Modifier.fillMaxWidth().onFocusChanged { onTyping(it.isFocused) },
                    )
                }
                Spacer(Modifier.width(8.dp))
                Chip("SAY", accent = true) { send() }
            }
        }
    }
}

@Composable
fun Chip(label: String, accent: Boolean = false, onClick: () -> Unit) {
    val interaction = remember { MutableInteractionSource() }
    val pressed by interaction.collectIsPressedAsState()
    val shape = RoundedCornerShape(3.dp)
    BasicText(
        label,
        style = if (accent) Ash.button.copy(fontSize = 12.sp) else Ash.choice.copy(fontSize = 12.sp),
        modifier = Modifier
            .background(
                when {
                    accent -> Ash.Accent.copy(alpha = if (pressed) 0.75f else 0.92f)
                    pressed -> Ash.Accent.copy(alpha = 0.16f)
                    else -> Ash.Paper.copy(alpha = 0.05f)
                }, shape,
            )
            .border(1.dp, if (accent) Color.Transparent else Ash.Paper.copy(alpha = 0.14f), shape)
            .clickable(interactionSource = interaction, indication = null, onClick = onClick)
            .padding(horizontal = 11.dp, vertical = 8.dp),
    )
}

/** A line someone calls out as you pass: a subtitle, no panel, nothing to answer. */
@Composable
fun BarkSubtitle(bark: Pair<String, String>?, modifier: Modifier = Modifier) {
    val last = remember { arrayOfNulls<Pair<String, String>>(1) }
    if (bark != null) last[0] = bark
    AnimatedVisibility(bark != null, enter = fadeIn(tween(250)), exit = fadeOut(tween(600)), modifier = modifier) {
        val b = last[0] ?: return@AnimatedVisibility
        Column(
            Modifier.widthIn(max = 520.dp).background(Color(0x8008090B), RoundedCornerShape(4.dp))
                .padding(horizontal = 14.dp, vertical = 8.dp),
            horizontalAlignment = Alignment.CenterHorizontally,
        ) {
            BasicText(b.first.uppercase(), style = Ash.speaker)
            Spacer(Modifier.height(3.dp))
            BasicText(b.second, style = Ash.dialogue.copy(fontSize = 15.sp, lineHeight = 21.sp, textAlign = TextAlign.Center,
                shadow = Shadow(Ash.Shadow, blurRadius = 6f)))
        }
    }
}
