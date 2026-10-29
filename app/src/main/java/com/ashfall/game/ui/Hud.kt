package com.ashfall.game.ui

import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.core.animateDpAsState
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.tween
import androidx.compose.animation.animateColorAsState
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.animation.scaleIn
import androidx.compose.animation.scaleOut
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.ExperimentalFoundationApi
import androidx.compose.foundation.clickable
import androidx.compose.foundation.combinedClickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsPressedAsState
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicText
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.remember
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.scale
import androidx.compose.ui.draw.shadow
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Shadow
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.em
import androidx.compose.ui.unit.sp

/** FPS readout; tapping it cycles the quality preset, long-pressing cycles the perf probes. */
@OptIn(ExperimentalFoundationApi::class)
@Composable
fun StatsChip(fps: Int, quality: String, hint: String, hintVisible: Boolean, notice: String?, onTap: () -> Unit,
              onLongPress: () -> Unit = {}, modifier: Modifier = Modifier) {
    val hintAlpha by animateFloatAsState(if (hintVisible) 0.7f else 0f, tween(900), label = "hint")
    Column(modifier, horizontalAlignment = Alignment.End) {
        BasicText(
            if (fps > 0) "$fps fps · $quality" else quality,
            style = Ash.chip,
            modifier = Modifier
                .background(Color(0x6B08090B), RoundedCornerShape(3.dp))
                .border(1.dp, Color(0x0FFFFFFF), RoundedCornerShape(3.dp))
                .combinedClickable(onClick = onTap, onLongClick = onLongPress)
                .padding(horizontal = 8.dp, vertical = 5.dp),
        )
        Spacer(Modifier.height(8.dp))
        BasicText(hint, style = Ash.chip.copy(textAlign = TextAlign.End, lineHeight = 15.sp), modifier = Modifier.alpha(hintAlpha))
        AnimatedVisibility(visible = notice != null, enter = fadeIn(), exit = fadeOut()) {
            BasicText(notice ?: "", style = Ash.chip.copy(color = Ash.Accent), modifier = Modifier.padding(top = 6.dp))
        }
    }
}

@Composable
fun Reticle(near: Boolean, hidden: Boolean) {
    val size by animateDpAsState(if (near) 9.dp else 4.dp, tween(150), label = "reticleSize")
    val color by animateColorAsState(if (near) Ash.Accent.copy(alpha = 0.9f) else Ash.Paper.copy(alpha = 0.38f), tween(150), label = "reticleColor")
    val alpha by animateFloatAsState(if (hidden) 0f else 1f, tween(150), label = "reticleAlpha")
    Box(Modifier.fillMaxSize(), contentAlignment = Alignment.Center) {
        Box(Modifier.size(size).alpha(alpha).shadow(3.dp, CircleShape).background(color, CircleShape))
    }
}

@Composable
fun TalkButton(visible: Boolean, label: String, onClick: () -> Unit, modifier: Modifier = Modifier) {
    AnimatedVisibility(
        visible = visible,
        enter = fadeIn(tween(160)) + scaleIn(initialScale = 0.85f),
        exit = fadeOut(tween(120)) + scaleOut(targetScale = 0.85f),
        modifier = modifier,
    ) {
        val interaction = remember { MutableInteractionSource() }
        val pressed by interaction.collectIsPressedAsState()
        Box(
            Modifier
                .scale(if (pressed) 0.96f else 1f)
                .shadow(14.dp, RoundedCornerShape(26.dp))
                .background(Ash.Accent.copy(alpha = 0.92f), RoundedCornerShape(26.dp))
                .border(1.dp, Ash.Accent.copy(alpha = 0.5f), RoundedCornerShape(26.dp))
                .clickable(interactionSource = interaction, indication = null, onClick = onClick)
                .height(52.dp)
                .widthIn(min = 84.dp)
                .padding(horizontal = 22.dp),
            contentAlignment = Alignment.Center,
        ) {
            BasicText(label, style = Ash.button)
        }
    }
}

@Composable
fun LoadingVeil(visible: Boolean, subtitle: String = "BUILDING THE VILLAGE") {
    AnimatedVisibility(visible = visible, enter = fadeIn(tween(0)), exit = fadeOut(tween(800))) {
        Column(
            Modifier.fillMaxSize().background(Ash.Ink),
            verticalArrangement = Arrangement.Center,
            horizontalAlignment = Alignment.CenterHorizontally,
        ) {
            BasicText("ASHFALL", style = Ash.title.copy(fontSize = 22.sp, letterSpacing = 0.3.em, fontFamily = FontFamily.Serif))
            Spacer(Modifier.height(12.dp))
            BasicText(subtitle, style = Ash.caption.copy(color = Ash.Paper.copy(alpha = 0.45f), letterSpacing = 0.24.em))
        }
    }
}
