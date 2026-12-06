package com.ashfall.game.ui

import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.border
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.interaction.collectIsPressedAsState
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.text.BasicText
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.geometry.Size
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.StrokeCap
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.semantics.Role
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.ashfall.game.NativeEngine
import kotlin.math.min

/** Joystick output, read by the frame loop every frame (plain fields: no recomposition). */
class StickState {
    @Volatile var x = 0f
    @Volatile var y = 0f
    /** Pushed well past the rim (forwards): sprint without lifting the thumb. */
    @Volatile var overpush = false
}

/**
 * Floating joystick: it appears wherever the thumb lands in the left zone, which is far
 * more forgiving on phones than a fixed stick. Idle, it shows a faint hint.
 */
@Composable
fun MovePad(stick: StickState, modifier: Modifier = Modifier) {
    var origin by remember { mutableStateOf<Offset?>(null) }
    var knob by remember { mutableStateOf(Offset.Zero) }
    val activeAlpha by animateFloatAsState(if (origin != null) 1f else 0.5f, label = "stick")

    Box(
        modifier.pointerInput(Unit) {
            val radius = 56.dp.toPx()
            val deadZone = 0.08f
            awaitEachGesture {
                val down = awaitFirstDown(requireUnconsumed = false)
                val start = down.position
                origin = start
                knob = Offset.Zero
                try {
                    while (true) {
                        val event = awaitPointerEvent()
                        val change = event.changes.firstOrNull { it.id == down.id } ?: break
                        if (!change.pressed) break
                        var d = change.position - start
                        val len = d.getDistance()
                        stick.overpush = len > radius * 1.45f && d.y < -radius * 0.8f
                        if (len > radius) d *= radius / len
                        knob = d
                        val mag = min(1f, len / radius)
                        val scaled = if (mag < deadZone) 0f else (mag - deadZone) / (1f - deadZone)
                        val k = if (len > 0.001f) scaled / mag else 0f
                        stick.x = (d.x / radius) * k
                        stick.y = (-d.y / radius) * k
                        change.consume()
                    }
                } finally {
                    // also runs when the pad leaves composition mid-drag (e.g. dialogue opens)
                    origin = null
                    knob = Offset.Zero
                    stick.x = 0f
                    stick.y = 0f
                    stick.overpush = false
                }
            }
        },
    ) {
        Canvas(Modifier.fillMaxSize()) {
            val baseR = 62.dp.toPx()
            val center = origin ?: Offset(30.dp.toPx() + baseR, size.height - 30.dp.toPx() - baseR)
            // the ring: a faint filled disc with a hairline, so it reads without a hard edge
            drawCircle(Color(0x33000000).copy(alpha = 0.55f * activeAlpha), baseR, center)
            drawCircle(Ash.Paper.copy(alpha = 0.16f * activeAlpha), baseR, center, style = Stroke(1.dp.toPx()))
            val k = center + knob
            // the knob: white at 55% with a soft drop shadow, the way iOS draws a scroll knob
            drawCircle(Color(0x1A000000), 27.dp.toPx(), k + Offset(0f, 3.dp.toPx()))
            drawCircle(Ash.Paper.copy(alpha = 0.55f * activeAlpha), 27.dp.toPx(), k)
            drawCircle(Ash.Paper.copy(alpha = 0.85f), 27.dp.toPx(), k, style = Stroke(1.dp.toPx()))
        }
    }
}

/** Drag anywhere on the right to look around (same 0.0028 rad per CSS pixel as the spike). */
@Composable
fun LookPad(modifier: Modifier = Modifier, sensitivity: Float = 1.1f) {
    Box(
        modifier.pointerInput(Unit) {
            val radPerPx = 0.0028f / density * sensitivity
            awaitEachGesture {
                val down = awaitFirstDown(requireUnconsumed = false)
                var last = down.position
                while (true) {
                    val event = awaitPointerEvent()
                    val change = event.changes.firstOrNull { it.id == down.id } ?: break
                    if (!change.pressed) break
                    val d = change.position - last
                    last = change.position
                    if (d != Offset.Zero) NativeEngine.addLook(d.x * radPerPx, d.y * radPerPx)
                    change.consume()
                }
            }
        },
    )
}

/**
 * Sprint toggle with a stamina ring (empty ring = winded). Sprinting also kicks in when the move
 * stick is pushed far past its rim, and with Shift on a keyboard.
 */
@Composable
fun SprintButton(on: Boolean, stamina: Float, onToggle: () -> Unit, modifier: Modifier = Modifier) {
    val winded = stamina < 0
    val level by animateFloatAsState(kotlin.math.abs(stamina), label = "stamina")
    Box(
        modifier.size(58.dp).clickable(interactionSource = remember { MutableInteractionSource() }, indication = null, onClick = onToggle),
        contentAlignment = Alignment.Center,
    ) {
        Canvas(Modifier.fillMaxSize()) {
            val r = size.minDimension / 2 - 3.dp.toPx()
            val track = if (on) Ash.Accent.copy(alpha = 0.18f) else Color(0x33000000)
            drawCircle(track, r)
            drawCircle(Ash.Paper.copy(alpha = 0.14f), r, style = Stroke(1.5f.dp.toPx()))
            drawArc(
                if (winded) Ash.Danger else Ash.Accent, -90f, 360f * level, false,
                topLeft = Offset(center.x - r, center.y - r), size = Size(r * 2, r * 2),
                style = Stroke(2.5f.dp.toPx(), cap = StrokeCap.Round),
            )
        }
        BasicText(
            "RUN",
            style = Ash.button.copy(
                color = if (on) Ash.Accent else Ash.Paper.copy(alpha = 0.85f),
                fontSize = 11.sp,
                fontWeight = FontWeight.SemiBold,
            ),
        )
    }
}

@Composable
fun CombatButtons(
    onBlade: () -> Unit,
    onGuard: (Boolean) -> Unit,
    onDodge: () -> Unit,
    swordEquip: Int,
    onToggleSword: () -> Unit,
    modifier: Modifier = Modifier,
    before: @Composable () -> Unit = {},
) {
    val guardNow by rememberUpdatedState(onGuard)
    var guarding by remember { mutableStateOf(false) }
    val armed = swordEquip == NativeEngine.SWORD_DRAWN
    val toggleLabel = when (swordEquip) {
        NativeEngine.SWORD_DRAWN -> "SHEATH"
        NativeEngine.SWORD_DRAWING -> "DRAWING"
        NativeEngine.SWORD_SHEATHING -> "STOWING"
        else -> "DRAW"
    }
    Row(modifier, horizontalArrangement = Arrangement.spacedBy(8.dp), verticalAlignment = Alignment.CenterVertically) {
        before()
        CombatTapButton(toggleLabel, onToggleSword, enabled = armed || swordEquip == NativeEngine.SWORD_SHEATHED)
        CombatTapButton("DODGE", onDodge)
        val guardInput = if (!armed) Modifier else Modifier.pointerInput(Unit) {
            awaitEachGesture {
                val down = awaitFirstDown()
                down.consume()
                try {
                    guarding = true
                    guardNow(true)
                    while (true) {
                        val change = awaitPointerEvent().changes.firstOrNull { it.id == down.id } ?: break
                        val x = change.position.x
                        val y = change.position.y
                        if (!change.pressed || change.isConsumed || x < 0f || y < 0f || x >= size.width || y >= size.height) break
                        change.consume()
                    }
                } finally {
                    guarding = false
                    guardNow(false)
                }
            }
        }
        CombatButton("GUARD", armed && guarding, guardInput, enabled = armed)
        CombatTapButton("BLADE", onBlade, enabled = armed)
    }
}

@Composable
private fun CombatTapButton(label: String, onTap: () -> Unit, enabled: Boolean = true) {
    val interaction = remember { MutableInteractionSource() }
    val pressed by interaction.collectIsPressedAsState()
    CombatButton(label, pressed, Modifier.clickable(
        interactionSource = interaction, indication = null, role = Role.Button, onClick = onTap, enabled = enabled,
    ), enabled)
}

@Composable
private fun CombatButton(label: String, pressed: Boolean, input: Modifier, enabled: Boolean) {
    Box(
        Modifier.size(56.dp).clip(Ash.pill)
            .background(if (pressed) Ash.Accent else Ash.Glass)
            .border(1.dp, Ash.GlassStroke, Ash.pill)
            .then(input),
        contentAlignment = Alignment.Center,
    ) {
        val color = if (pressed) Ash.Ink else Ash.Paper.copy(alpha = if (enabled) 1f else .44f)
        BasicText(label, style = Ash.button.copy(color = color, fontSize = 10.sp))
    }
}
