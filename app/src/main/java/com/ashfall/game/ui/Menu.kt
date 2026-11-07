package com.ashfall.game.ui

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
import androidx.compose.foundation.layout.heightIn
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.width
import androidx.compose.foundation.layout.widthIn
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicText
import androidx.compose.foundation.text.BasicTextField
import androidx.compose.foundation.verticalScroll
import androidx.compose.runtime.Composable
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateMapOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.setValue
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.draw.alpha
import androidx.compose.ui.focus.onFocusChanged
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.text.input.PasswordVisualTransformation
import androidx.compose.ui.text.input.VisualTransformation
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.ashfall.game.GraphicsSettings
import com.ashfall.game.Quality
import com.ashfall.game.Upscaler
import com.ashfall.game.Weather
import com.ashfall.game.llm.EnvImport
import com.ashfall.game.llm.LlmConfig
import com.ashfall.game.llm.LlmRouter
import com.ashfall.game.llm.ProviderSettings
import kotlinx.coroutines.launch
import java.util.Locale
import kotlin.math.roundToInt

data class MenuState(
    val weather: Weather, val sound: Boolean, val graphics: String, val showFps: Boolean,
    val storyTitle: String?, val aiLabel: String, val journal: String,
)

class MenuActions(
    val resume: () -> Unit,
    val map: () -> Unit,
    val weather: () -> Unit,
    val sound: () -> Unit,
    val graphics: () -> Unit,
    val fps: () -> Unit,
    val ai: () -> Unit,
    val newStory: () -> Unit,
    val perfReport: () -> Unit,
)

/** Pause menu: the world stops behind it. */
@OptIn(ExperimentalLayoutApi::class)
@Composable
fun PauseMenu(s: MenuState, a: MenuActions) {
    var confirmNew by remember { mutableStateOf(false) }
    MenuSheet(title = "PAUSED", onClose = a.resume) {
        Section("JOURNEY")
        BasicText(s.journal, style = Ash.chip.copy(fontSize = 12.sp, lineHeight = 17.sp, color = Ash.Paper.copy(alpha = 0.8f)))
        Spacer(Modifier.height(8.dp))
        Setting("World map", "Open ›", a.map)
        Section("WORLD")
        Setting("Weather", s.weather.label(), a.weather)
        Setting("Sound", if (s.sound) "On" else "Off", a.sound)
        Section("GRAPHICS")
        Setting("Graphics", "${s.graphics}  ›", a.graphics)
        Setting("FPS counter", if (s.showFps) "Shown" else "Hidden", a.fps)
        Setting("Perf report", "Run ›", a.perfReport)
        Section("STORY")
        Setting("AI providers", s.aiLabel, a.ai)
        Setting(
            if (confirmNew) "Tap again: forget this story and world?" else "New story, new world",
            s.storyTitle ?: "—",
        ) { if (confirmNew) a.newStory() else confirmNew = true }
        Spacer(Modifier.height(16.dp))
        Row { Spacer(Modifier.weight(1f)); Chip("RESUME  ›", accent = true, onClick = a.resume) }
    }
}

/**
 * Every graphics option, applied live. The presets are a row at the top; touching any option below
 * turns the selection into CUSTOM. Each option says in one line what it buys and what it costs, and
 * the strip at the top shows the result as you change things (fps, GPU time, the resolution drawn).
 */
@Composable
fun GraphicsMenu(g: GraphicsSettings, screenShort: Int, fps: Int, gpuMs: Float, renderScale: Float,
                 onChange: (GraphicsSettings) -> Unit, onClose: () -> Unit) {
    val preset = g.preset()
    val render = g.renderShort(screenShort.takeIf { it > 0 } ?: 720)
    val drawn = if (g.dynamicFps > 0) (render * renderScale).roundToInt() else render
    val upscaling = screenShort > 0 && (render < screenShort || g.dynamicFps > 0)
    MenuSheet(title = "GRAPHICS", onClose = onClose) {
        // live result
        val parts = buildList {
            if (fps > 0) add("$fps fps")
            if (gpuMs >= 0f) add(String.format(Locale.US, "GPU %.1f ms", gpuMs))
            add(if (upscaling) "${drawn}p → ${screenShort}p ${if (g.engineUpscales(screenShort)) "SGSR" else "bilinear"}" else "${drawn}p native")
        }
        BasicText(parts.joinToString("   ·   "), style = Ash.chip.copy(fontSize = 11.sp, color = Ash.Accent))
        Spacer(Modifier.height(4.dp))
        BasicText("Changes apply right away. GPU time is the number to watch: under 16.7 ms holds 60 fps, under 33 ms holds 30.",
            style = Ash.chip.copy(fontSize = 10.sp, lineHeight = 14.sp))

        Section("PRESET")
        Pills(Quality.entries.map { it to it.label.lowercase().replaceFirstChar { c -> c.titlecase() } }, preset) { onChange(it.settings) }
        if (preset == null) {
            Spacer(Modifier.height(5.dp))
            BasicText("Custom: your own mix below. Pick a preset to start over from it.", style = Ash.chip.copy(fontSize = 10.sp))
        }

        Section("RESOLUTION")
        val resOptions = buildList {
            for (r in GraphicsSettings.RESOLUTIONS) if (screenShort <= 0 || r < screenShort) add(r to "${r}p")
            // a preset's 720 on a 720p screen is native: keep its value so it still reads as that preset
            val native = if (g.resolution <= 0 || (screenShort > 0 && g.resolution >= screenShort)) g.resolution else 0
            add(native to if (screenShort > 0) "Native ${screenShort}p" else "Native")
        }
        Option("Render resolution", "The biggest GPU cost: pixels drawn scale with its square. 600p draws 30% fewer than 720p.",
            resOptions, g.resolution) { onChange(g.copy(resolution = it)) }
        Option("Upscaler",
            if (upscaling) "SGSR sharpens edges back when the scene is smaller than the screen (about 1–2 ms on these GPUs). Bilinear is free but soft."
            else "Nothing to upscale at native resolution.",
            Upscaler.entries.map { it to it.label }, g.upscaler, enabled = upscaling) { onChange(g.copy(upscaler = it)) }
        Option("Dynamic resolution", "Holds the frame rate by drawing up to 35% fewer pixels only when the GPU falls behind; full resolution otherwise.",
            GraphicsSettings.DYNAMIC_FPS.map { it to if (it == 0) "Off" else "$it fps" }, g.dynamicFps) { onChange(g.copy(dynamicFps = it)) }

        Section("LIGHT")
        Option("Shadows", "High has soft edges (4 lookups a pixel). Off also skips drawing the shadow map.",
            listOf(0 to "Off", 1 to "Low", 2 to "Medium", 3 to "High"), g.shadows) { onChange(g.copy(shadows = it)) }
        Option("Normal maps", "Surface relief on nearby textures. Subtle on the painted style, costs texture reads.",
            onOff, g.normalMaps) { onChange(g.copy(normalMaps = it)) }
        Option("Sun shafts", "Light rays when facing the sun. Nearly free when the sun is off screen.",
            onOff, g.sunShafts) { onChange(g.copy(sunShafts = it)) }

        Section("WORLD")
        Option("Grass distance", "Grass blades are thin, dense geometry: the heaviest thing to fill on low-end GPUs.",
            listOf(20 to "Near", 32 to "Medium", 48 to "Far"), g.grassDistance) { onChange(g.copy(grassDistance = it)) }
        Option("Detail distance", "How far small props and plant clumps are drawn.",
            listOf(75 to "Short", 90 to "Medium", 100 to "Full"), g.detailDistance) { onChange(g.copy(detailDistance = it)) }
        Option("Building outlines", "Ink lines on buildings and props (an extra pass over them). People always keep theirs.",
            onOff, g.outlines) { onChange(g.copy(outlines = it)) }

        Section("IMAGE")
        Option("Anti-aliasing", "FXAA: smooths jagged edges in one cheap pass.", onOff, g.fxaa) { onChange(g.copy(fxaa = it)) }
        Option("Texture filtering", "Keeps the ground sharp at shallow angles. Some GPUs (Mali) ignore it.",
            listOf(1 to "1x", 2 to "2x", 4 to "4x"), g.anisotropy) { onChange(g.copy(anisotropy = it)) }

        Spacer(Modifier.height(16.dp))
        Row { Spacer(Modifier.weight(1f)); Chip("DONE", accent = true, onClick = onClose) }
    }
}

private val onOff = listOf(false to "Off", true to "On")

/** One option: its name and what it costs on the left, the choices as pills. */
@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun <T> Option(name: String, hint: String, options: List<Pair<T, String>>, value: T, enabled: Boolean = true,
                       onPick: (T) -> Unit) {
    Column(Modifier.fillMaxWidth().padding(vertical = 6.dp).alpha(if (enabled) 1f else 0.45f)) {
        BasicText(name, style = Ash.choice)
        Spacer(Modifier.height(2.dp))
        BasicText(hint, style = Ash.chip.copy(fontSize = 10.sp, lineHeight = 14.sp))
        Spacer(Modifier.height(6.dp))
        Pills(options, value, enabled, onPick)
    }
}

@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun <T> Pills(options: List<Pair<T, String>>, value: T?, enabled: Boolean = true, onPick: (T) -> Unit) {
    FlowRow(horizontalArrangement = Arrangement.spacedBy(6.dp), verticalArrangement = Arrangement.spacedBy(6.dp)) {
        for ((v, label) in options) {
            val on = v == value
            val shape = RoundedCornerShape(3.dp)
            BasicText(
                label,
                style = if (on) Ash.button.copy(fontSize = 12.sp) else Ash.choice.copy(fontSize = 12.sp),
                modifier = Modifier
                    .background(if (on) Ash.Accent.copy(alpha = 0.92f) else Ash.Paper.copy(alpha = 0.05f), shape)
                    .border(1.dp, if (on) Color.Transparent else Ash.Paper.copy(alpha = 0.14f), shape)
                    .clickable(enabled = enabled && !on) { onPick(v) }
                    .heightIn(min = 34.dp)
                    .padding(horizontal = 12.dp, vertical = 8.dp),
            )
        }
    }
}

/**
 * Provider setup: same names, keys and order as roleplay-cli. Paste its `.env` to fill everything at
 * once (only provider keys and PROVIDER_ORDER are read), switch providers on and off, reorder the
 * routing, and test each one.
 */
@Composable
fun AiSettings(config: LlmConfig, router: LlmRouter, onChange: (LlmConfig) -> Unit, onTyping: (Boolean) -> Unit,
               onClose: () -> Unit) {
    var env by remember { mutableStateOf<String?>(null) }
    var notice by remember { mutableStateOf<String?>(null) }
    var open by remember { mutableStateOf<String?>(null) }
    val results = remember { mutableStateMapOf<String, String>() }
    val scope = rememberCoroutineScope()
    MenuSheet(title = "AI PROVIDERS", onClose = onClose) {
        BasicText(
            "People talk through these, tried top to bottom: if one fails, rate-limits or times out, the next answers. " +
                "Keys stay on this phone.",
            style = Ash.chip.copy(fontSize = 11.sp, lineHeight = 15.sp),
        )
        Spacer(Modifier.height(10.dp))
        if (env == null) {
            Row(horizontalArrangement = Arrangement.spacedBy(7.dp)) {
                Chip("PASTE .env") { env = "" }
            }
        } else {
            Field("Paste your roleplay-cli .env", env!!, onTyping, multiline = true) { env = it }
            Spacer(Modifier.height(7.dp))
            Row(horizontalArrangement = Arrangement.spacedBy(7.dp)) {
                Chip("IMPORT", accent = true) {
                    val (next, n) = EnvImport.apply(config, env!!)
                    onChange(next)
                    notice = "Imported $n provider key${if (n == 1) "" else "s"}"
                    env = null
                }
                Chip("CANCEL") { env = null }
            }
        }
        notice?.let { Spacer(Modifier.height(6.dp)); BasicText(it, style = Ash.chip.copy(color = Ash.Accent)) }
        Section("ROUTING ORDER")
        for (p in config.providers) {
            val id = p.kind.id
            val expanded = open == id
            Column(
                Modifier.fillMaxWidth().padding(vertical = 3.dp)
                    .background(Ash.Paper.copy(alpha = if (expanded) 0.06f else 0.03f), RoundedCornerShape(3.dp))
                    .padding(horizontal = 10.dp, vertical = 8.dp),
            ) {
                Row(verticalAlignment = Alignment.CenterVertically) {
                    BasicText(if (p.enabled) "●" else "○", style = Ash.choice.copy(color = if (p.usable) Ash.Accent else Ash.Muted),
                        modifier = Modifier.clickable { onChange(config.with(p.copy(enabled = !p.enabled))) }.padding(end = 8.dp))
                    Column(Modifier.weight(1f).clickable { open = if (expanded) null else id }) {
                        BasicText(p.kind.label, style = Ash.choice)
                        BasicText(
                            when {
                                !p.enabled -> "off"
                                p.usable -> p.model
                                p.kind.needsKey -> "no key"
                                else -> "not set up"
                            },
                            style = Ash.chip,
                        )
                    }
                    BasicText("▲", style = Ash.choice, modifier = Modifier.clickable { onChange(config.move(p.kind, -1)) }.padding(8.dp))
                    BasicText("▼", style = Ash.choice, modifier = Modifier.clickable { onChange(config.move(p.kind, 1)) }.padding(8.dp))
                }
                if (expanded) {
                    Spacer(Modifier.height(6.dp))
                    if (p.kind.needsKey) Field("API key", p.apiKey, onTyping, secret = true) { onChange(config.with(p.copy(apiKey = it.trim(), touched = true))) }
                    Field("Model", p.model, onTyping) { onChange(config.with(p.copy(model = it.trim(), touched = true))) }
                    Field("Base URL", p.baseUrl, onTyping) { onChange(config.with(p.copy(baseUrl = it.trim(), touched = true))) }
                    Spacer(Modifier.height(6.dp))
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        Chip("TEST") {
                            results[id] = "Testing…"
                            scope.launch { results[id] = router.test(p) }
                        }
                        Spacer(Modifier.width(8.dp))
                        BasicText(results[id] ?: "", style = Ash.chip.copy(fontSize = 11.sp), modifier = Modifier.weight(1f))
                    }
                }
            }
        }
        Spacer(Modifier.height(14.dp))
        Row { Spacer(Modifier.weight(1f)); Chip("DONE", accent = true, onClick = onClose) }
    }
}

@Composable
private fun Field(label: String, value: String, onTyping: (Boolean) -> Unit, secret: Boolean = false, multiline: Boolean = false,
                  onValue: (String) -> Unit) {
    var reveal by remember { mutableStateOf(false) }
    Column(Modifier.padding(vertical = 3.dp)) {
        Row {
            BasicText(label.uppercase(), style = Ash.chip.copy(fontSize = 9.sp), modifier = Modifier.weight(1f))
            if (secret && value.isNotEmpty())
                BasicText(if (reveal) "HIDE" else "SHOW", style = Ash.chip.copy(fontSize = 9.sp), modifier = Modifier.clickable { reveal = !reveal })
        }
        Spacer(Modifier.height(3.dp))
        BasicTextField(
            value, onValue,
            textStyle = Ash.choice.copy(fontSize = 13.sp),
            cursorBrush = SolidColor(Ash.Accent),
            singleLine = !multiline,
            visualTransformation = if (secret && !reveal) PasswordVisualTransformation() else VisualTransformation.None,
            modifier = Modifier.fillMaxWidth()
                .then(if (multiline) Modifier.heightIn(min = 90.dp, max = 180.dp) else Modifier)
                .background(Ash.Paper.copy(alpha = 0.06f), RoundedCornerShape(3.dp))
                .border(1.dp, Ash.Paper.copy(alpha = 0.14f), RoundedCornerShape(3.dp))
                .padding(horizontal = 10.dp, vertical = 8.dp)
                .onFocusChanged { onTyping(it.isFocused) },
        )
    }
}

@Composable
private fun MenuSheet(title: String, onClose: () -> Unit, content: @Composable () -> Unit) {
    Box(Modifier.fillMaxSize().background(Color(0xB30B0C0E)).clickable(onClick = onClose).imePadding(), contentAlignment = Alignment.Center) {
        val shape = RoundedCornerShape(6.dp)
        Column(
            Modifier.padding(16.dp).widthIn(max = 560.dp).fillMaxWidth()
                .background(Ash.Panel, shape).border(1.dp, Ash.Accent.copy(alpha = 0.3f), shape)
                .clickable(enabled = false) {}
                .verticalScroll(rememberScrollState())
                .padding(horizontal = 22.dp, vertical = 18.dp),
        ) {
            BasicText(title, style = Ash.title)
            Spacer(Modifier.height(8.dp))
            content()
        }
    }
}

@Composable
private fun Section(name: String) {
    Spacer(Modifier.height(16.dp))
    BasicText(name, style = Ash.speaker)
    Spacer(Modifier.height(8.dp))
}

@Composable
private fun Setting(name: String, value: String, onClick: () -> Unit) {
    Row(
        Modifier.fillMaxWidth().clickable(onClick = onClick).padding(vertical = 9.dp),
        verticalAlignment = Alignment.CenterVertically,
    ) {
        BasicText(name, style = Ash.choice, modifier = Modifier.weight(1f))
        BasicText(value, style = Ash.choice.copy(color = Ash.Accent))
    }
}
