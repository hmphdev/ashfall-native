package com.ashfall.game.ui

import androidx.activity.compose.BackHandler
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.core.FastOutSlowInEasing
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.slideInVertically
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.BoxWithConstraints
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.safeDrawingPadding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.CircleShape
import androidx.compose.foundation.verticalScroll
import androidx.compose.foundation.text.BasicText
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.shadow
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Shadow
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.ashfall.game.Quality
import com.ashfall.game.Weather
import com.ashfall.game.game.Quest

/**
 * The first thing you see: the world alive behind a quiet title card.
 *
 * Continue resumes the saved story; a new story asks five questions, then writes one. Everything
 * else you'd want before you start walking (graphics, sound, weather, AI providers) sits in one
 * grouped list under it, so you never have to start a story to change a setting. Deliberately a
 * single column so it holds up on a phone in landscape.
 */
@Composable
fun TitleScreen(
    campaignTitle: String?,
    embers: Int,
    beacon: Boolean,
    ready: Boolean,
    aiLabel: String,
    quality: Quality,
    sound: Boolean,
    weather: Weather,
    onContinue: () -> Unit,
    onBegin: () -> Unit,
    onNewStory: () -> Unit,
    onAi: () -> Unit,
    onGraphics: () -> Unit,
    onToggleSound: () -> Unit,
    onWeather: () -> Unit,
) {
    var confirmNew by remember { mutableStateOf(false) }
    var entered by remember { mutableStateOf(false) }
    LaunchedEffect(Unit) { entered = true }

    Box(
        Modifier.fillMaxSize().background(
            Brush.verticalGradient(
                0f to Color(0x33000000),
                0.42f to Color(0xB3000000),
                0.75f to Color(0xF2000000),
                1f to Color(0xFF000000),
            ),
        ),
    ) {
        BoxWithConstraints(Modifier.fillMaxSize()) {
            val compact = maxHeight < 430.dp
            val hero = if (compact) Ash.heroSmall else Ash.hero
            val gapAfterHero = if (compact) 6.dp else 10.dp

            AnimatedVisibility(
                entered,
                enter = fadeIn(tween(600)) + slideInVertically(tween(600, easing = FastOutSlowInEasing)) { it / 30 },
                modifier = Modifier.fillMaxSize(),
            ) {
                Column(
                    Modifier.fillMaxSize().safeDrawingPadding()
                        .verticalScroll(rememberScrollState())
                        .padding(horizontal = 22.dp, vertical = if (compact) 12.dp else 20.dp),
                    horizontalAlignment = Alignment.CenterHorizontally,
                ) {
                    Spacer(Modifier.height(if (compact) 4.dp else 12.dp))

                    Row(verticalAlignment = Alignment.CenterVertically) {
                        EmberDot()
                        Spacer(Modifier.width(8.dp))
                        BasicText("A STORY IN THE ASH", style = Ash.kicker)
                    }
                    Spacer(Modifier.height(if (compact) 6.dp else 11.dp))
                    BasicText(
                        "ASHFALL",
                        style = hero.copy(shadow = Shadow(Color(0xCC000000), blurRadius = 26f)),
                    )
                    Spacer(Modifier.height(gapAfterHero))
                    BasicText(
                        if (compact) "Seven embers. One cold beacon. An endless world."
                        else "Seven embers. One cold beacon.\nAn endless world to cross.",
                        style = Ash.tagline.copy(textAlign = TextAlign.Center),
                    )

                    Spacer(Modifier.height(if (compact) 18.dp else 30.dp))
                    Column(Modifier.widthIn(max = 430.dp).fillMaxWidth()) {
                        when {
                            !ready -> PrimaryButton("Preparing the world", "Waking the fire", loading = true, onClick = {})
                            campaignTitle != null -> {
                                PrimaryButton("Continue", journeyLine(campaignTitle, embers, beacon), onClick = onContinue)
                                Spacer(Modifier.height(9.dp))
                                GhostButton("New story") { confirmNew = true }
                            }
                            else -> PrimaryButton("Begin", "Five questions, then the world", onClick = onBegin)
                        }
                    }

                    if (ready) {
                        SectionHeader("SETTINGS")
                        Group(Modifier.widthIn(max = 430.dp)) {
                            GroupRow(
                                "Graphics",
                                value = quality.label,
                                note = "Resolution, shadows, grass distance and what they cost",
                                chevron = true,
                                onClick = onGraphics,
                            )
                            GroupSeparator()
                            GroupControlRow("Sound", note = "Wind, water and fire") {
                                Toggle(sound, onToggleSound)
                            }
                            GroupSeparator()
                            GroupRow(
                                "Weather",
                                value = weather.label(),
                                note = "How often the sky turns",
                                chevron = true,
                                onClick = onWeather,
                            )
                            GroupSeparator()
                            GroupRow(
                                "AI providers",
                                value = aiLabel,
                                note = "How people talk. Keys stay on this phone.",
                                chevron = true,
                                onClick = onAi,
                            )
                        }
                    }

                    Spacer(Modifier.height(20.dp))
                    BasicText("Ashfall 0.1.0", style = Ash.footnote)
                    Spacer(Modifier.height(if (compact) 6.dp else 14.dp))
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

/** A confirmation sheet: centred, scrim behind it, back or a tap outside dismisses it. */
@Composable
fun NewStoryAlert(onCancel: () -> Unit, onConfirm: () -> Unit) {
    BackHandler { onCancel() }
    Box(
        Modifier.fillMaxSize().safeDrawingPadding().background(Ash.Scrim)
            .clickableNoRipple(onCancel),
        contentAlignment = Alignment.Center,
    ) {
        Column(
            Modifier.padding(24.dp).widthIn(max = 400.dp).fillMaxWidth()
                .clip(Ash.sheet)
                .background(Ash.Panel)
                .border(1.dp, Ash.Hairline, Ash.sheet)
                .clickableNoRipple {}
                .padding(24.dp),
        ) {
            BasicText("Start a new story?", style = Ash.alertTitle)
            Spacer(Modifier.height(8.dp))
            BasicText(
                "This erases your current story, everyone you've met and your progress in this world.",
                style = Ash.choice.copy(color = Ash.Muted),
            )
            Spacer(Modifier.height(20.dp))
            Row(horizontalArrangement = Arrangement.spacedBy(10.dp)) {
                Chip("Cancel", onClick = onCancel, modifier = Modifier.weight(1f))
                Chip("Start new", onClick = onConfirm, modifier = Modifier.weight(1f), danger = true)
            }
        }
    }
}

/** A dot in a circle, the quiet accent mark used next to headers. */
@Composable
fun AccentDot(modifier: Modifier = Modifier, size: androidx.compose.ui.unit.Dp = 5.dp) {
    Box(modifier.size(size).background(Ash.Accent, CircleShape))
}
