package com.ashfall.game.ui

import androidx.compose.animation.core.animateFloatAsState
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.clickable
import androidx.compose.foundation.interaction.MutableInteractionSource
import androidx.compose.foundation.layout.size
import androidx.compose.foundation.text.BasicText
import androidx.compose.ui.Alignment
import androidx.compose.ui.geometry.Size
import androidx.compose.foundation.gestures.awaitEachGesture
import androidx.compose.foundation.gestures.awaitFirstDown
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Modifier
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.input.pointer.pointerInput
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
 * more forgiving on phones than the web spike's fixed stick. Idle, it shows a faint hint.
 */
@Composable
fun MovePad(stick: StickState, modifier: Modifier = Modifier) {
    var origin by remember { mutableStateOf<Offset?>(null) }
    var knob by remember { mutableStateOf(Offset.Zero) }
    val activeAlpha by animateFloatAsState(if (origin != null) 1f else 0.55f, label = "stick")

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
            val baseR = 65.dp.toPx()
            val center = origin ?: Offset(28.dp.toPx() + baseR, size.height - 28.dp.toPx() - baseR)
            drawCircle(Color(0x4D08090B).copy(alpha = 0.3f * activeAlpha), baseR, center)
            drawCircle(Color(0x38E9E1D3).copy(alpha = 0.22f * activeAlpha), baseR, center, style = Stroke(1.dp.toPx()))
            val k = center + knob
            drawCircle(Color(0x10000000), 28.dp.toPx(), k + Offset(0f, 4.dp.toPx()))
            drawCircle(Color(0x38E9E1D3).copy(alpha = 0.22f * activeAlpha), 26.dp.toPx(), k)
            drawCircle(Color(0x66E9E1D3).copy(alpha = 0.4f * activeAlpha), 26.dp.toPx(), k, style = Stroke(1.dp.toPx()))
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
        modifier.size(64.dp).clickable(interactionSource = remember { MutableInteractionSource() }, indication = null, onClick = onToggle),
        contentAlignment = Alignment.Center,
    ) {
        Canvas(Modifier.fillMaxSize()) {
            val r = size.minDimension / 2 - 3.dp.toPx()
            drawCircle(Color(if (on) 0x66C9A36A else 0x4D08090B), r)
            drawCircle(Color(0x30E9E1D3), r, style = Stroke(2.dp.toPx()))
            drawArc(
                if (winded) Color(0xCCD0503C) else Color(0xE6C9A36A), -90f, 360f * level, false,
                topLeft = Offset(center.x - r, center.y - r), size = Size(r * 2, r * 2),
                style = Stroke(3.dp.toPx()),
            )
        }
        BasicText("RUN", style = Ash.button.copy(color = if (on) Ash.Ink else Ash.Paper.copy(alpha = 0.8f), fontSize = 11.sp))
    }
}
