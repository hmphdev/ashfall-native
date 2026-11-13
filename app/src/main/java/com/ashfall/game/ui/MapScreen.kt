package com.ashfall.game.ui

import android.graphics.Bitmap
import androidx.compose.foundation.Canvas
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.gestures.detectDragGestures
import androidx.compose.foundation.gestures.detectTapGestures
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.aspectRatio
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.fillMaxWidth
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicText
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.clip
import androidx.compose.ui.geometry.Offset
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Path
import androidx.compose.ui.graphics.asImageBitmap
import androidx.compose.ui.graphics.drawscope.Stroke
import androidx.compose.ui.graphics.drawscope.rotate
import androidx.compose.ui.graphics.nativeCanvas
import androidx.compose.ui.input.pointer.pointerInput
import androidx.compose.ui.platform.LocalDensity
import androidx.compose.ui.unit.IntOffset
import androidx.compose.ui.unit.IntSize
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.ashfall.game.NativeEngine
import com.ashfall.game.game.Landmarks
import com.ashfall.game.game.SaveState
import com.ashfall.game.game.Site
import kotlinx.coroutines.Dispatchers
import kotlinx.coroutines.delay
import kotlinx.coroutines.withContext

/** Where a fast travel to a place puts you: just outside it, on its south side, looking in. */
fun arrivalNear(s: Site): Triple<Float, Float, Float> {
    val r = when (s.kind) { "city" -> 60f; "village" -> 32f; "ruins" -> 24f; "oasis" -> 22f; "outpost" -> 16f; else -> 10f }
    return Triple(s.x, s.z + r * 1.2f, 0f)
}

/**
 * The world map: the land drawn from the world generator around you, the places you've found, the
 * embers you've heard of, home, and you. Drag to look around, +/- to zoom. Places you've walked into
 * can be travelled to.
 */
@Composable
fun MapScreen(save: SaveState, landmarks: Landmarks, px: Float, pz: Float, yaw: Float,
              onTravel: (Site) -> Unit, onClose: () -> Unit) {
    val zooms = floatArrayOf(4f, 8f, 16f, 32f)
    var zoom by remember { mutableStateOf(1) }
    var cx by remember { mutableFloatStateOf(px) }
    var cz by remember { mutableFloatStateOf(pz) }
    var bitmap by remember { mutableStateOf<Bitmap?>(null) }
    var bmCentre by remember { mutableStateOf(Triple(px, pz, zooms[1])) }
    var selected by remember { mutableStateOf<Site?>(null) }
    val imgSize = 192
    LaunchedEffect(cx, cz, zoom) {
        delay(120)  // let a drag settle
        val mpp = zooms[zoom]
        val (x, z) = cx to cz
        val px2 = withContext(Dispatchers.Default) { NativeEngine.mapImage(x, z, mpp, imgSize) }
        if (px2.size == imgSize * imgSize) {
            bitmap = Bitmap.createBitmap(px2, imgSize, imgSize, Bitmap.Config.ARGB_8888)
            bmCentre = Triple(x, z, mpp)
        }
    }
    val density = LocalDensity.current
    val paint = remember {
        android.graphics.Paint().apply {
            isAntiAlias = true
            textAlign = android.graphics.Paint.Align.CENTER
            setShadowLayer(4f, 0f, 1f, android.graphics.Color.BLACK)
            typeface = android.graphics.Typeface.create(android.graphics.Typeface.SANS_SERIF, android.graphics.Typeface.NORMAL)
        }
    }
    Box(Modifier.fillMaxSize().background(Ash.Scrim).clickable(onClick = onClose), contentAlignment = Alignment.Center) {
        Column(
            Modifier.padding(18.dp).widthIn(max = 620.dp).fillMaxWidth()
                .clip(Ash.sheet)
                .background(Ash.Panel)
                .border(1.dp, Ash.Hairline, Ash.sheet)
                .clickable(enabled = false) {}
                .padding(16.dp),
        ) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                BasicText("The world", style = Ash.title, modifier = Modifier.weight(1f))
                Chip("−") { zoom = (zoom + 1).coerceAtMost(zooms.lastIndex) }
                Spacer(Modifier.padding(3.dp))
                Chip("+") { zoom = (zoom - 1).coerceAtLeast(0) }
                Spacer(Modifier.padding(3.dp))
                Chip("Me") { cx = px; cz = pz }
                Spacer(Modifier.padding(3.dp))
                Chip("Close", accent = true, onClick = onClose)
            }
            Spacer(Modifier.height(12.dp))
            Box(
                Modifier.fillMaxWidth().aspectRatio(1.35f)
                    .clip(Ash.card)
                    .border(1.dp, Ash.Hairline, Ash.card),
            ) {
                Canvas(
                    Modifier.fillMaxSize()
                        .pointerInput(zoom) {
                            detectDragGestures { change, drag ->
                                change.consume()
                                val mppScreen = zooms[zoom] * imgSize / this.size.height.toFloat()
                                cx -= drag.x * mppScreen
                                cz -= drag.y * mppScreen
                            }
                        }
                        .pointerInput(save.sites, zoom, cx, cz) {
                            detectTapGestures { tap ->
                                val mppScreen = zooms[zoom] * imgSize / this.size.height.toFloat()
                                val wx = cx + (tap.x - this.size.width / 2f) * mppScreen
                                val wz = cz + (tap.y - this.size.height / 2f) * mppScreen
                                selected = save.sites.minByOrNull { (it.x - wx) * (it.x - wx) + (it.z - wz) * (it.z - wz) }
                                    ?.takeIf { kotlin.math.hypot(it.x - wx, it.z - wz) < 26 * mppScreen }
                            }
                        },
                ) {
                    val mppScreen = zooms[zoom] * 192 / size.height
                    fun sx(x: Float) = size.width / 2 + (x - cx) / mppScreen
                    fun sz(z: Float) = size.height / 2 + (z - cz) / mppScreen
                    drawRect(Color(0xFF14171B))
                    bitmap?.let { bm ->
                        // the image covers its own centre and scale; place it where it belongs now
                        val (bx, bz, bmpp) = bmCentre
                        val side = 192 * bmpp / mppScreen
                        drawImage(bm.asImageBitmap(), dstOffset = IntOffset((sx(bx) - side / 2).toInt(), (sz(bz) - side / 2).toInt()),
                            dstSize = IntSize(side.toInt(), side.toInt()))
                    }
                    paint.textSize = with(density) { 11.sp.toPx() }
                    paint.color = android.graphics.Color.rgb(245, 245, 247)
                    for (s in save.sites) {
                        val x = sx(s.x); val y = sz(s.z)
                        if (x < -40 || y < -40 || x > size.width + 40 || y > size.height + 40) continue
                        val visited = s.id in save.visitedIds
                        val r = if (s.kind == "city") 7f else 4.5f
                        drawCircle(Color.Black.copy(alpha = 0.55f), r + 2f, Offset(x, y))
                        drawCircle(if (visited) Ash.Accent else Ash.Paper.copy(alpha = 0.75f), r, Offset(x, y))
                        if (selected?.id == s.id) drawCircle(Ash.Accent, r + 5f, Offset(x, y), style = Stroke(2f))
                        drawContext.canvas.nativeCanvas.drawText(s.name, x, y - r - 6f, paint)
                    }
                    for (sh in landmarks.shrines) {
                        val found = (save.embers shr sh.biome) and 1 == 1
                        val heard = (save.revealed shr sh.biome) and 1 == 1
                        if (!found && !heard) continue
                        val x = sx(sh.x); val y = sz(sh.z)
                        val c = if (found) Color(0x88FFB070) else Ash.Ember
                        val p = Path().apply { moveTo(x, y - 8); lineTo(x + 6, y); lineTo(x, y + 8); lineTo(x - 6, y); close() }
                        drawPath(p, c)
                    }
                    landmarks.home?.let { h ->
                        drawCircle(Color(0xFFFFD27A), 6f, Offset(sx(h.x), sz(h.z)))
                        drawCircle(Color(0xFF8A4A10), 3f, Offset(sx(h.x), sz(h.z)))
                    }
                    // you: an arrow pointing where you face
                    val ux = sx(px); val uy = sz(pz)
                    rotate(Math.toDegrees(-yaw.toDouble()).toFloat(), Offset(ux, uy)) {
                        val p = Path().apply { moveTo(ux, uy - 11); lineTo(ux + 7, uy + 7); lineTo(ux, uy + 3); lineTo(ux - 7, uy + 7); close() }
                        drawPath(p, Color.Black.copy(alpha = 0.5f))
                        drawPath(p, Color.White, style = Stroke(2f))
                    }
                }
            }
            Spacer(Modifier.height(12.dp))
            val sel = selected
            Row(verticalAlignment = Alignment.CenterVertically, horizontalArrangement = Arrangement.spacedBy(8.dp)) {
                if (sel == null) {
                    BasicText("Drag to look around. Tap a place you've visited to travel there.", style = Ash.chip,
                        modifier = Modifier.weight(1f))
                } else {
                    BasicText("${sel.name} · ${sel.kind}", style = Ash.action, modifier = Modifier.weight(1f))
                    if (sel.id in save.visitedIds) Chip("Travel", accent = true) { onTravel(sel) }
                    else BasicText("not visited yet", style = Ash.chip)
                }
            }
        }
    }
}
