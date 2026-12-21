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
import androidx.compose.foundation.ExperimentalFoundationApi
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.combinedClickable
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsPressedAsState
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.layout.width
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
import androidx.compose.ui.draw.clip
import androidx.compose.ui.draw.scale
import androidx.compose.ui.draw.shadow
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Brush
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.Shadow
import androidx.compose.ui.graphics.nativeCanvas
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.semantics.ProgressBarRangeInfo
import androidx.compose.ui.semantics.contentDescription
import androidx.compose.ui.semantics.progressBarRangeInfo
import androidx.compose.ui.semantics.semantics
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.em
import androidx.compose.ui.unit.sp
import com.ashfall.game.NativeEngine
import kotlin.math.roundToInt

/** FPS readout; tapping it cycles the quality preset, long-pressing cycles the perf probes. */
@OptIn(ExperimentalFoundationApi::class)
@Composable
fun StatsChip(fps: Int, quality: String, hint: String, hintVisible: Boolean, notice: String?, onTap: () -> Unit,
              onLongPress: () -> Unit = {}, modifier: Modifier = Modifier) {
    val hintAlpha by animateFloatAsState(if (hintVisible) 0.7f else 0f, tween(900), label = "hint")
    Column(modifier, horizontalAlignment = Alignment.End) {
        if (fps > 0 || quality.isNotEmpty()) BasicText(
            if (fps > 0) "$fps fps · $quality" else quality,
            style = Ash.stat,
            modifier = Modifier
                .clip(RoundedCornerShape(10.dp))
                .background(Ash.Glass)
                .border(1.dp, Ash.GlassStroke, RoundedCornerShape(10.dp))
                .combinedClickable(onClick = onTap, onLongClick = onLongPress)
                .padding(horizontal = 11.dp, vertical = 7.dp),
        )
        Spacer(Modifier.height(8.dp))
        BasicText(hint, style = Ash.chip.copy(textAlign = TextAlign.End, lineHeight = 16.sp), modifier = Modifier.alpha(hintAlpha))
        AnimatedVisibility(visible = notice != null, enter = fadeIn(), exit = fadeOut()) {
            BasicText(
                notice ?: "",
                style = Ash.chip.copy(color = Ash.Accent),
                modifier = Modifier
                    .padding(top = 8.dp)
                    .clip(RoundedCornerShape(9.dp))
                    .background(Ash.Glass)
                    .padding(horizontal = 9.dp, vertical = 5.dp),
            )
        }
    }
}

/** Small diegetic cold readout: appears only when the air bites or core warmth drops. */
@Composable
fun ColdChip(feelsLike: Float, warmth: Float, modifier: Modifier = Modifier) {
    val show = feelsLike < 12f || warmth < 0.85f
    val freezing = warmth < 0.25f || feelsLike < 0f
    AnimatedVisibility(visible = show, enter = fadeIn(tween(350)), exit = fadeOut(tween(500)), modifier = modifier) {
        BasicText(
            "❄ ${feelsLike.roundToInt()}°C · ${if (freezing) "Freezing" else "Cold"}",
            style = Ash.chip.copy(
                color = if (freezing) Ash.Danger else Ash.Paper.copy(alpha = 0.85f),
                fontSize = 11.sp,
                lineHeight = 14.sp,
            ),
            modifier = Modifier
                .clip(RoundedCornerShape(10.dp))
                .background(Ash.Glass)
                .border(1.dp, Ash.GlassStroke, RoundedCornerShape(10.dp))
                .padding(horizontal = 9.dp, vertical = 5.dp),
        )
    }
}

@Composable
fun CombatHud(status: Int, swordEquip: Int, health: () -> Float, posture: () -> Float,
              stamina: () -> Float, modifier: Modifier = Modifier) {
    if (status == NativeEngine.COMBAT_NONE) return
    val prompt = when (status) {
        NativeEngine.COMBAT_DUEL -> if (swordEquip == NativeEngine.SWORD_DRAWN) "Hold GUARD to block"
            else if (swordEquip == NativeEngine.SWORD_SHEATHED) "Tap DRAW to ready your blade"
            else null
        NativeEngine.COMBAT_LOCK -> "Blade lock — tap BLADE fast"
        NativeEngine.COMBAT_DOWNED -> "Downed — respawning…"
        NativeEngine.COMBAT_PERILOUS -> "Perilous attack — DODGE now"
        NativeEngine.COMBAT_DEATHBLOW -> if (swordEquip == NativeEngine.SWORD_DRAWN) "Deathblow — tap BLADE"
            else if (swordEquip == NativeEngine.SWORD_SHEATHED) "Tap DRAW to ready your blade"
            else null
        else -> null
    }
    Column(
        modifier.width(196.dp).background(Ash.Glass, RoundedCornerShape(8.dp))
            .padding(horizontal = 9.dp, vertical = 6.dp),
        verticalArrangement = Arrangement.spacedBy(4.dp),
    ) {
        CombatMeter("Health", Ash.Danger, health)
        CombatMeter("Posture", Ash.Accent, posture)
        val winded = stamina() < 0f
        CombatMeter(if (winded) "Winded" else "Stamina", if (winded) Ash.Danger else Ash.Paper) { kotlin.math.abs(stamina()) }
        if (prompt != null) BasicText(
            prompt,
            Modifier.fillMaxWidth(),
            style = Ash.chip.copy(color = Ash.Paper, fontSize = 11.sp, textAlign = TextAlign.Center),
        )
    }
}

@Composable
private fun CombatMeter(label: String, color: Color, level: () -> Float) {
    Row(verticalAlignment = Alignment.CenterVertically) {
        BasicText(label, Modifier.width(49.dp), style = Ash.chip.copy(fontSize = 10.sp))
        Canvas(Modifier.weight(1f).height(5.dp).clip(CircleShape).semantics {
            contentDescription = label
            progressBarRangeInfo = ProgressBarRangeInfo(level().coerceIn(0f, 1f), 0f..1f)
        }) {
            drawRect(Ash.Paper.copy(alpha = 0.2f))
            drawRect(color, size = Size(size.width * level().coerceIn(0f, 1f), size.height))
        }
    }
}

@Composable
fun Reticle(near: Boolean, hidden: Boolean) {
    val size by animateDpAsState(if (near) 9.dp else 4.dp, tween(150), label = "reticleSize")
    val color by animateColorAsState(if (near) Ash.Accent.copy(alpha = 0.95f) else Ash.Paper.copy(alpha = 0.45f), tween(150), label = "reticleColor")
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
                .shadow(14.dp, Ash.pill, ambientColor = Color(0x55FF9A3C), spotColor = Color(0x55FF9A3C))
                .clip(Ash.pill)
                .background(Ash.Accent)
                .clickable(interactionSource = interaction, indication = null, onClick = onClick)
                .height(50.dp)
                .widthIn(min = 84.dp)
                .padding(horizontal = 24.dp),
            contentAlignment = Alignment.Center,
        ) {
            BasicText(label, style = Ash.prominent)
        }
    }
}

@Composable
fun LoadingVeil(visible: Boolean, subtitle: String = "BUILDING THE VILLAGE") {
    AnimatedVisibility(visible = visible, enter = fadeIn(tween(400)), exit = fadeOut(tween(800))) {
        Column(
            Modifier.fillMaxSize().background(Ash.Ink),
            verticalArrangement = Arrangement.Center,
            horizontalAlignment = Alignment.CenterHorizontally,
        ) {
            BasicText("ASHFALL", style = Ash.heroSmall.copy(letterSpacing = (-0.03f).em))
            Spacer(Modifier.height(12.dp))
            BasicText(subtitle, style = Ash.footnote)
        }
    }
}

/** Something to show on the compass: a bearing (radians clockwise from north) and how to draw it. */
data class CompassMark(val bearing: Float, val color: Color, val big: Boolean = false, val label: String = "")

/**
 * The compass along the top: cardinal letters and ticks scroll as you turn; marks for the places
 * you've found. Shows ±100° around where you face.
 */
@Composable
fun CompassStrip(yawNow: () -> Float, marks: List<CompassMark>, modifier: Modifier = Modifier) {
    // yaw is read inside the draw block, so turning only redraws the strip (no recomposition)
    val density = LocalDensity.current
    val paint = remember {
        android.graphics.Paint().apply {
            isAntiAlias = true
            textAlign = android.graphics.Paint.Align.CENTER
            typeface = android.graphics.Typeface.create(android.graphics.Typeface.SANS_SERIF, android.graphics.Typeface.NORMAL)
        }
    }
    Canvas(modifier.width(300.dp).height(30.dp)) {
        val w = size.width
        val yaw = yawNow()
        val cx = w / 2
        val span = (100.0 * Math.PI / 180.0).toFloat()
        fun x(rel: Float) = cx + rel / span * (w / 2)
        // a soft fade at the edges so the strip melts into the world instead of ending
        drawRect(Brush.horizontalGradient(
            listOf(Color(0x00000000), Color(0x55000000), Color(0x55000000), Color(0x00000000))))
        // ticks every 15 degrees, letters on the cardinals
        for (i in 0 until 24) {
            val b = (i * 15.0 * Math.PI / 180.0).toFloat()
            val rel = com.ashfall.game.game.Compass.relative(b, yaw)
            if (kotlin.math.abs(rel) > span) continue
            val px = x(rel)
            val fade = 1f - kotlin.math.abs(rel) / span
            if (i % 6 == 0) {
                paint.textSize = with(density) { 12.sp.toPx() }
                paint.color = android.graphics.Color.argb((fade * 220).toInt(), 245, 245, 247)
                drawContext.canvas.nativeCanvas.drawText(listOf("N", "E", "S", "W")[i / 6], px, size.height * 0.72f, paint)
            } else {
                drawLine(
                    Ash.Paper.copy(alpha = 0.35f * fade),
                    Offset(px, size.height * 0.68f),
                    Offset(px, size.height * (if (i % 2 == 0) 0.95f else 0.85f)),
                    strokeWidth = 1.5f,
                )
            }
        }
        for (m in marks) {
            val rel = com.ashfall.game.game.Compass.relative(m.bearing, yaw)
            val clamped = rel.coerceIn(-span, span)
            val px = x(clamped)
            val r = if (m.big) 5.5f else 3.5f
            val c = if (kotlin.math.abs(rel) > span) m.color.copy(alpha = 0.45f) else m.color
            // a little diamond
            val path = Path().apply {
                moveTo(px, size.height * 0.22f - r); lineTo(px + r, size.height * 0.22f)
                lineTo(px, size.height * 0.22f + r); lineTo(px - r, size.height * 0.22f); close()
            }
            drawPath(path, c)
        }
        drawLine(
            Ash.Accent,
            Offset(cx, size.height * 0.52f),
            Offset(cx, size.height),
            strokeWidth = 2f,
        )
    }
}

/** The current goal, small, under the menu button: the spine, a sentence of situation. */
@Composable
fun ObjectiveLine(text: String, modifier: Modifier = Modifier) {
    Column(modifier) {
        BasicText(
            text,
            style = Ash.chip.copy(
                color = Ash.Paper.copy(alpha = 0.85f),
                fontSize = 12.sp,
                lineHeight = 16.sp,
                shadow = Shadow(Ash.Shadow, blurRadius = 6f),
            ),
            modifier = Modifier.widthIn(max = 250.dp),
        )
    }
}

/** A big line in the middle of the screen for a moment (a notice worth savouring). */
@Composable
fun Toast(title: String?, subtitle: String?) {
    val last = remember { arrayOfNulls<String>(2) }
    if (title != null) { last[0] = title; last[1] = subtitle }
    AnimatedVisibility(title != null, enter = fadeIn(tween(500)) + scaleIn(initialScale = 0.92f), exit = fadeOut(tween(900))) {
        Box(Modifier.fillMaxSize(), contentAlignment = Alignment.Center) {
            Column(Modifier.padding(bottom = 120.dp), horizontalAlignment = Alignment.CenterHorizontally) {
                BasicText(
                    last[0] ?: "",
                    style = Ash.title.copy(fontSize = 26.sp, letterSpacing = (-0.02f).em,
                        shadow = Shadow(Color(0xCC000000), blurRadius = 16f), textAlign = TextAlign.Center),
                )
                if (!last[1].isNullOrBlank()) {
                    Spacer(Modifier.height(6.dp))
                    BasicText(
                        last[1] ?: "",
                        style = Ash.chip.copy(shadow = Shadow(Ash.Shadow, blurRadius = 8f), textAlign = TextAlign.Center),
                    )
                }
            }
        }
    }
}
