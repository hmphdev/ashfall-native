package com.ashfall.game.ui

import androidx.activity.compose.BackHandler
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.core.FastOutSlowInEasing
import androidx.compose.animation.core.LinearEasing
import androidx.compose.animation.core.RepeatMode
import androidx.compose.animation.core.Spring
import androidx.compose.animation.core.animateFloat
import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.animation.core.infiniteRepeatable
import androidx.compose.animation.core.rememberInfiniteTransition
import androidx.compose.animation.core.spring
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.slideInVertically
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsPressedAsState
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicText
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.shadow
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Shadow
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.graphicsLayer
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.text.style.TextOverflow
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.ashfall.game.game.Quest

/**
 * The first thing you see: the world alive behind a quiet title card. Continue resumes the saved
 * story; a new story asks five questions, then writes one. Deliberately a single column so it holds
 * up on a phone in landscape.
 */
@Composable
fun TitleScreen(
    campaignTitle: String?,
    embers: Int,
    beacon: Boolean,
    ready: Boolean,
    aiLabel: String,
    onContinue: () -> Unit,
    onBegin: () -> Unit,
    onNewStory: () -> Unit,
    onAi: () -> Unit,
) {
    var confirmNew by remember { mutableStateOf(false) }
    var entered by remember { mutableStateOf(false) }
    LaunchedEffect(Unit) { entered = true }

    Box(
        Modifier.fillMaxSize().background(
            Brush.verticalGradient(
                0f to Color(0x1F0B0C0E),
                0.4f to Color(0xB30B0C0E),
                0.72f to Color(0xEB0B0C0E),
                1f to Color(0xFF0B0C0E),
            ),
        ),
    ) {
        BoxWithConstraints(Modifier.fillMaxSize()) {
            val compact = maxHeight < 420.dp
            val hero = if (compact) Ash.hero.copy(fontSize = 38.sp, lineHeight = 42.sp) else Ash.hero

            AnimatedVisibility(
                entered,
                enter = fadeIn(tween(700)) + slideInVertically(tween(700, easing = FastOutSlowInEasing)) { it / 24 },
                modifier = Modifier.fillMaxSize(),
            ) {
                Column(
                    Modifier.fillMaxSize().safeDrawingPadding()
                        .padding(horizontal = 26.dp, vertical = if (compact) 12.dp else 20.dp),
                    horizontalAlignment = Alignment.CenterHorizontally,
                ) {
                    Spacer(Modifier.weight(1f))

                    Row(verticalAlignment = Alignment.CenterVertically) {
                        EmberPulse()
                        Spacer(Modifier.width(8.dp))
                        BasicText("A STORY IN THE ASH", style = Ash.kicker)
                    }
                    Spacer(Modifier.height(if (compact) 8.dp else 13.dp))
                    BasicText("ASHFALL", style = hero.copy(shadow = Shadow(Color(0x99000000), blurRadius = 22f)))
                    Spacer(Modifier.height(if (compact) 7.dp else 11.dp))
                    BasicText(
                        if (compact) "Seven embers. One cold beacon. An endless world."
                        else "Seven embers. One cold beacon.\nAn endless world to cross.",
                        style = Ash.tagline.copy(textAlign = TextAlign.Center),
                    )

                    Spacer(Modifier.height(if (compact) 20.dp else 32.dp))
                    Column(Modifier.widthIn(max = 420.dp).fillMaxWidth()) {
                        when {
                            !ready -> PrimaryAction("Preparing the world", "Waking the fire", loading = true, onClick = {})
                            campaignTitle != null -> {
                                PrimaryAction("Continue", journeyLine(campaignTitle, embers, beacon), onClick = onContinue)
                                Spacer(Modifier.height(9.dp))
                                SecondaryAction("New Story") { confirmNew = true }
                            }
                            else -> PrimaryAction("Begin", "Five questions, then the world", onClick = onBegin)
                        }
                        Spacer(Modifier.height(10.dp))
                        Row(
                            Modifier.fillMaxWidth(),
                            horizontalArrangement = Arrangement.Center,
                            verticalAlignment = Alignment.CenterVertically,
                        ) {
                            BasicText(
                                "AI · $aiLabel ›",
                                style = Ash.footnote,
                                modifier = Modifier.clip(RoundedCornerShape(8.dp))
                                    .clickable(role = Role.Button, onClick = onAi)
                                    .padding(horizontal = 10.dp, vertical = 11.dp),
                            )
                        }
                    }

                    Spacer(Modifier.height(if (compact) 10.dp else 18.dp))
                    Spacer(Modifier.weight(0.35f))
                }
            }
        }

        if (confirmNew) NewStoryAlert(onCancel = { confirmNew = false }, onConfirm = {
            confirmNew = false
            onNewStory()
        })
    }
}

private fun journeyLine(title: String, embers: Int, beacon: Boolean): String {
    val progress = when {
        beacon -> "the beacon burns"
        embers >= Quest.TOTAL -> "all seven embers"
        embers == 0 -> "the first ember waits"
        else -> "$embers of ${Quest.TOTAL} embers"
    }
    return "$title · $progress"
}

@Composable
private fun PrimaryAction(title: String, note: String?, loading: Boolean = false, onClick: () -> Unit) {
    val haptics = LocalHapticFeedback.current
    val interaction = remember { MutableInteractionSource() }
    val pressed by interaction.collectIsPressedAsState()
    val scale by animateFloatAsState(if (pressed) 0.98f else 1f, spring(stiffness = Spring.StiffnessMediumLow), label = "primary-press")
    val shape = RoundedCornerShape(18.dp)
    val colors = if (loading) listOf(Ash.Paper.copy(alpha = 0.09f), Ash.Paper.copy(alpha = 0.06f))
    else listOf(Color(0xFFFFC078), Color(0xFFDDA35D))

    Row(
        Modifier.fillMaxWidth().heightIn(min = 62.dp)
            .graphicsLayer { scaleX = scale; scaleY = scale }
            .shadow(if (loading) 0.dp else 18.dp, shape, ambientColor = Color(0x55FF9A3C), spotColor = Color(0x55FF9A3C))
            .clip(shape)
            .background(Brush.linearGradient(colors), shape)
            .clickable(interactionSource = interaction, indication = null, enabled = !loading, role = Role.Button) {
                haptics.performHapticFeedback(HapticFeedbackType.TextHandleMove)
                onClick()
            }
            .padding(horizontal = 20.dp, vertical = 13.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        if (loading) {
            LoadingArc()
            Spacer(Modifier.width(12.dp))
        }
        Column(Modifier.weight(1f)) {
            BasicText(
                title,
                style = Ash.prominent.copy(color = if (loading) Ash.Paper.copy(alpha = 0.78f) else Color(0xFF191308)),
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
            )
            if (note != null) BasicText(
                note,
                style = Ash.prominentNote.copy(color = if (loading) Ash.Paper.copy(alpha = 0.45f) else Color(0x99191308)),
                maxLines = 1,
                overflow = TextOverflow.Ellipsis,
            )
        }
        if (!loading) {
            Spacer(Modifier.width(12.dp))
            BasicText("›", style = Ash.prominent.copy(fontSize = 24.sp, color = Color(0x99191308)))
        }
    }
}

@Composable
private fun SecondaryAction(label: String, modifier: Modifier = Modifier, danger: Boolean = false, onClick: () -> Unit) {
    val haptics = LocalHapticFeedback.current
    val interaction = remember { MutableInteractionSource() }
    val pressed by interaction.collectIsPressedAsState()
    val scale by animateFloatAsState(if (pressed) 0.98f else 1f, spring(stiffness = Spring.StiffnessMediumLow), label = "secondary-press")
    val shape = RoundedCornerShape(16.dp)

    Box(
        modifier.fillMaxWidth().heightIn(min = 50.dp)
            .graphicsLayer { scaleX = scale; scaleY = scale }
            .clip(shape)
            .background(if (danger) Color(0xFFC24A3D) else Color(0x1FFFFFFF), shape)
            .border(1.dp, if (danger) Color.Transparent else Ash.Hairline, shape)
            .clickable(interactionSource = interaction, indication = null, role = Role.Button) {
                haptics.performHapticFeedback(HapticFeedbackType.TextHandleMove)
                onClick()
            }
            .padding(horizontal = 18.dp, vertical = 13.dp),
        contentAlignment = Alignment.Center,
    ) {
        BasicText(label, style = Ash.action, maxLines = 1, overflow = TextOverflow.Ellipsis)
    }
}

@Composable
private fun NewStoryAlert(onCancel: () -> Unit, onConfirm: () -> Unit) {
    BackHandler { onCancel() }
    val shape = RoundedCornerShape(24.dp)
    Box(
        Modifier.fillMaxSize().safeDrawingPadding()
            .background(Color(0xB8000000))
            .clickable(interactionSource = remember { MutableInteractionSource() }, indication = null, onClick = onCancel),
        contentAlignment = Alignment.Center,
    ) {
        Column(
            Modifier.padding(22.dp).widthIn(max = 400.dp).fillMaxWidth()
                .shadow(32.dp, shape)
                .clip(shape)
                .background(Color(0xF2131519), shape)
                .border(1.dp, Ash.Hairline, shape)
                .clickable(interactionSource = remember { MutableInteractionSource() }, indication = null) {}
                .padding(24.dp),
        ) {
            BasicText("Start a new story?", style = Ash.alertTitle)
            Spacer(Modifier.height(10.dp))
            BasicText(
                "This erases your current story, everyone you've met and your progress in this world.",
                style = Ash.tagline.copy(fontSize = 14.sp, lineHeight = 20.sp),
            )
            Spacer(Modifier.height(22.dp))
            Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                SecondaryAction("Cancel", Modifier.weight(1f), onClick = onCancel)
                SecondaryAction("Start New", Modifier.weight(1f), danger = true, onClick = onConfirm)
            }
        }
    }
}

@Composable
private fun EmberPulse() {
    val transition = rememberInfiniteTransition(label = "ember")
    val glow by transition.animateFloat(
        0.35f,
        1f,
        infiniteRepeatable(tween(1500, easing = FastOutSlowInEasing), RepeatMode.Reverse),
        label = "ember-glow",
    )
    Box(Modifier.size(5.dp).alpha(glow).background(Ash.Ember, CircleShape))
}

@Composable
private fun LoadingArc() {
    val transition = rememberInfiniteTransition(label = "loading")
    val angle by transition.animateFloat(
        0f,
        360f,
        infiniteRepeatable(tween(900, easing = LinearEasing)),
        label = "loading-angle",
    )
    Canvas(Modifier.size(18.dp)) {
        drawArc(
            Ash.Paper.copy(alpha = 0.22f), 0f, 360f, useCenter = false,
            style = Stroke(width = 2.dp.toPx(), cap = StrokeCap.Round),
        )
        drawArc(
            Ash.Accent, angle, 90f, useCenter = false,
            style = Stroke(width = 2.dp.toPx(), cap = StrokeCap.Round),
        )
    }
}
