package com.ashfall.game.ui

import androidx.compose.foundation.ExperimentalFoundationApi
import androidx.compose.foundation.background
import androidx.compose.foundation.border
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Arrangement
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.ExperimentalLayoutApi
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
import androidx.compose.ui.draw.clip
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
    val woodland: (() -> Unit)? = null,
)

/**
 * Pause menu: the world stops behind it.
 *
 * The whole thing is three grouped lists, the way the Settings app reads: where you are, the world,
 * the story. Every row is a label and a value; nothing needs a caption to explain it.
 */
@Composable
fun PauseMenu(s: MenuState, a: MenuActions) {
    var confirmNew by remember { mutableStateOf(false) }
    MenuSheet(title = "Paused", onClose = a.resume, action = { Chip("Resume", accent = true, onClick = a.resume) }) {
        SectionHeader("JOURNEY")
        Group {
            GroupRow("Story", value = s.storyTitle ?: "—", note = s.journal.replace("\n", "  ·  "))
            GroupSeparator()
            GroupRow("World map", value = "Open", chevron = true, onClick = a.map)
            a.woodland?.let { visit ->
                GroupSeparator()
                GroupRow("Visit woodland trail", note = "Explore without changing your story or save", chevron = true, onClick = visit)
            }
        }

        SectionHeader("WORLD")
        Group {
            GroupRow("Weather", value = s.weather.label(), note = "How often the sky turns", chevron = true, onClick = a.weather)
            GroupSeparator()
            GroupControlRow("Sound", note = "Wind, water and fire") { Toggle(s.sound, a.sound) }
        }

        SectionHeader("GRAPHICS")
        Group {
            GroupRow(
                "Graphics",
                value = s.graphics,
                note = "Resolution, shadows, grass distance",
                chevron = true,
                onClick = a.graphics,
            )
            GroupSeparator()
            GroupControlRow("FPS counter", note = "Shown on the HUD") { Toggle(s.showFps, a.fps) }
            GroupSeparator()
            GroupRow("Perf report", value = "Run", note = "Cycles effects off to see what they cost", chevron = true, onClick = a.perfReport)
        }

        SectionHeader("STORY")
        Group {
            GroupRow("AI providers", value = s.aiLabel, note = "How people talk. Keys stay on this phone.", chevron = true, onClick = a.ai)
            GroupSeparator()
            GroupRow(
                if (confirmNew) "Tap again to erase this story" else "New story, new world",
                note = if (confirmNew) "Everyone you've met and found goes with it" else (s.storyTitle ?: "—"),
                onClick = { if (confirmNew) a.newStory() else confirmNew = true },
            )
        }
        Spacer(Modifier.height(20.dp))
        GhostButton("Back to the world", onClick = a.resume)
    }
}

/**
 * Every graphics option, applied live. The presets are a row at the top; touching any option below
 * turns the selection into CUSTOM. Each option says in one line what it buys and what it costs, and
 * the strip at the top shows the result as you change things (fps, GPU time, the resolution drawn).
 */
@Composable
fun GraphicsMenu(g: GraphicsSettings, screenShort: Int, screenLong: Int, fps: Int, gpuMs: Float, renderScale: Float,
                 onChange: (GraphicsSettings) -> Unit, onClose: () -> Unit) {
    val preset = g.preset()
    val render = g.renderShort(screenShort.takeIf { it > 0 } ?: 720, screenLong)
    val drawn = if (g.dynamicFps > 0) (render * renderScale).roundToInt() else render
    val upscaling = screenShort > 0 && (render < screenShort || g.dynamicFps > 0)
    MenuSheet(title = "Graphics", onClose = onClose, action = { Chip("Done", accent = true, onClick = onClose) }) {
        // live result
        val parts = buildList {
            if (fps > 0) add("$fps fps")
            if (gpuMs >= 0f) add(String.format(Locale.US, "GPU %.1f ms", gpuMs))
            add(if (upscaling) "${drawn}p → ${screenShort}p ${if (g.engineUpscales(screenShort)) "SGSR" else "bilinear"}" else "${drawn}p native")
        }
        Group {
            GroupCustom {
                Row(verticalAlignment = Alignment.CenterVertically) {
                    BasicText(parts.joinToString("   ·   "), style = Ash.stat.copy(color = Ash.Accent))
                }
            }
            GroupSeparator()
            GroupCustom {
                BasicText(
                    "Changes apply right away. GPU time is the number to watch: under 16.7 ms holds 60 fps, under 33 ms holds 30.",
                    style = Ash.chip,
                )
            }
        }

        SectionHeader("PRESET")
        PillRow(
            Quality.entries.map { it to it.label.lowercase().replaceFirstChar { c -> c.titlecase() } },
            preset,
        ) { onChange(it.settings) }
        if (preset == Quality.SMOOTH) {
            Spacer(Modifier.height(6.dp))
            BasicText("Balanced scenery and lighting. The world renders smaller, especially on wide screens; menus stay sharp.", style = Ash.footnote)
        }
        if (preset == null) {
            Spacer(Modifier.height(6.dp))
            BasicText("Custom: your own mix below. Pick a preset to start over from it.", style = Ash.footnote)
        }

        SectionHeader("RESOLUTION")
        val resOptions = buildList {
            for (r in GraphicsSettings.RESOLUTIONS) if (screenShort <= 0 || r < screenShort) add(r to "${r}p")
            // a preset's 720 on a 720p screen is native: keep its value so it still reads as that preset
            val native = if (g.resolution <= 0 || (screenShort > 0 && g.resolution >= screenShort)) g.resolution else 0
            add(native to if (screenShort > 0) "Native ${screenShort}p" else "Native")
        }
        Option(
            "Render resolution",
            "Lower resolutions soften the world, not the menus. 360p draws one quarter as many pixels as 720p.",
            resOptions, g.resolution,
        ) { onChange(g.copy(resolution = it)) }
        Option(
            "Upscaler",
            if (upscaling) "SGSR sharpens edges back when the scene is smaller than the screen (about 1–2 ms on these GPUs). Bilinear is free but soft."
            else "Nothing to upscale at native resolution.",
            Upscaler.entries.map { it to it.label }, g.upscaler, enabled = upscaling,
        ) { onChange(g.copy(upscaler = it)) }
        Option(
            "Dynamic resolution",
            "Holds the frame rate by drawing up to 35% fewer pixels only when the GPU falls behind; full resolution otherwise.",
            GraphicsSettings.DYNAMIC_FPS.map { it to if (it == 0) "Off" else "$it fps" }, g.dynamicFps,
        ) { onChange(g.copy(dynamicFps = it)) }

        SectionHeader("LIGHT")
        Option(
            "Shadows",
            "High has soft edges (4 lookups a pixel). Off also skips drawing the shadow map.",
            listOf(0 to "Off", 1 to "Low", 2 to "Medium", 3 to "High"), g.shadows,
        ) { onChange(g.copy(shadows = it)) }
        Option(
            "Normal maps",
            "Surface relief on nearby textures. Subtle on the painted style, costs texture reads.",
            onOff, g.normalMaps,
        ) { onChange(g.copy(normalMaps = it)) }
        Option(
            "Sun shafts",
            "Light rays when facing the sun. Nearly free when the sun is off screen.",
            onOff, g.sunShafts,
        ) { onChange(g.copy(sunShafts = it)) }

        SectionHeader("WORLD")
        Option(
            "Grass distance",
            "Grass blades are thin, dense geometry: the heaviest thing to fill on low-end GPUs.",
            listOf(20 to "Near", 32 to "Medium", 48 to "Far"), g.grassDistance,
        ) { onChange(g.copy(grassDistance = it)) }
        Option(
            "Detail distance",
            "How far small props and plant clumps are drawn.",
            listOf(75 to "Short", 90 to "Medium", 100 to "Full"), g.detailDistance,
        ) { onChange(g.copy(detailDistance = it)) }
        Option(
            "Building outlines",
            "Ink lines on buildings and props (an extra pass over them). People always keep theirs.",
            onOff, g.outlines,
        ) { onChange(g.copy(outlines = it)) }

        SectionHeader("IMAGE")
        Option(
            "Anti-aliasing",
            "FXAA: smooths jagged edges in one cheap pass.",
            onOff, g.fxaa,
        ) { onChange(g.copy(fxaa = it)) }
        Option(
            "Texture filtering",
            "Keeps the ground sharp at shallow angles. Some GPUs (Mali) ignore it.",
            listOf(1 to "1x", 2 to "2x", 4 to "4x"), g.anisotropy,
        ) { onChange(g.copy(anisotropy = it)) }
    }
}

private val onOff = listOf(false to "Off", true to "On")

/**
 * One option: its name and what it costs on the left, the choices as a segmented control (or a row
 * of pills when the labels are too wide for one).
 */
@OptIn(ExperimentalLayoutApi::class)
@Composable
private fun <T> Option(name: String, hint: String, options: List<Pair<T, String>>, value: T, enabled: Boolean = true,
                       onPick: (T) -> Unit) {
    Column(Modifier.fillMaxWidth().padding(top = 8.dp).disabled(enabled)) {
        BasicText(name, style = Ash.action)
        Spacer(Modifier.height(2.dp))
        BasicText(hint, style = Ash.footnote)
        Spacer(Modifier.height(8.dp))
        val wide = options.any { it.second.length > 8 } || options.sumOf { it.second.length } > 18
        if (wide) PillRow(options, value) { onPick(it) }
        else Segmented(options, value) { onPick(it) }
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
    MenuSheet(title = "AI providers", onClose = onClose, action = { Chip("Done", accent = true, onClick = onClose) }) {
        BasicText(
            "People talk through these, tried top to bottom: if one fails, rate-limits or times out, the next answers. " +
                "Keys stay on this phone.",
            style = Ash.chip,
        )
        Spacer(Modifier.height(12.dp))
        if (env == null) {
            Chip("Paste .env") { env = "" }
        } else {
            Field("Paste your roleplay-cli .env", env!!, onTyping, multiline = true) { env = it }
            Spacer(Modifier.height(8.dp))
            Row(horizontalArrangement = Arrangement.spacedBy(7.dp)) {
                Chip("Import", accent = true) {
                    val (next, n) = EnvImport.apply(config, env!!)
                    onChange(next)
                    notice = "Imported $n provider key${if (n == 1) "" else "s"}"
                    env = null
                }
                Chip("Cancel") { env = null }
            }
        }
        notice?.let { Spacer(Modifier.height(8.dp)); BasicText(it, style = Ash.chip.copy(color = Ash.Accent)) }

        SectionHeader("ROUTING ORDER")
        for (p in config.providers) {
            val id = p.kind.id
            val expanded = open == id
            Group(Modifier.padding(vertical = 4.dp)) {
                GroupCustom {
                    Row(verticalAlignment = Alignment.CenterVertically) {
                        BasicText(
                            if (p.enabled) "●" else "○",
                            style = Ash.action.copy(color = if (p.usable) Ash.Accent else Ash.Faint, fontSize = 12.sp),
                            modifier = Modifier.clickable { onChange(config.with(p.copy(enabled = !p.enabled))) }.padding(end = 10.dp),
                        )
                        Column(
                            Modifier.weight(1f).clickable { open = if (expanded) null else id },
                        ) {
                            BasicText(p.kind.label, style = Ash.action)
                            BasicText(
                                when {
                                    !p.enabled -> "off"
                                    p.usable -> p.model
                                    p.kind.needsKey -> "no key"
                                    else -> "not set up"
                                },
                                style = Ash.footnote,
                            )
                        }
                        BasicText("▲", style = Ash.chip, modifier = Modifier.clickable { onChange(config.move(p.kind, -1)) }.padding(8.dp))
                        BasicText("▼", style = Ash.chip, modifier = Modifier.clickable { onChange(config.move(p.kind, 1)) }.padding(8.dp))
                    }
                }
                if (expanded) {
                    GroupSeparator()
                    GroupCustom {
                        Column {
                            if (p.kind.needsKey) Field("API key", p.apiKey, onTyping, secret = true) { onChange(config.with(p.copy(apiKey = it.trim(), touched = true))) }
                            Field("Model", p.model, onTyping) { onChange(config.with(p.copy(model = it.trim(), touched = true))) }
                            Field("Fast model (writing help)", p.fastModel, onTyping) { onChange(config.with(p.copy(fastModel = it.trim(), touched = true))) }
                            Field("Base URL", p.baseUrl, onTyping) { onChange(config.with(p.copy(baseUrl = it.trim(), touched = true))) }
                            Spacer(Modifier.height(8.dp))
                            Row(verticalAlignment = Alignment.CenterVertically) {
                                Chip("Test") {
                                    results[id] = "Testing…"
                                    scope.launch { results[id] = router.test(p) }
                                }
                                Spacer(Modifier.width(10.dp))
                                BasicText(results[id] ?: "", style = Ash.chip, modifier = Modifier.weight(1f))
                            }
                        }
                    }
                }
            }
        }
    }
}

@Composable
private fun Field(label: String, value: String, onTyping: (Boolean) -> Unit, secret: Boolean = false, multiline: Boolean = false,
                  onValue: (String) -> Unit) {
    var reveal by remember { mutableStateOf(false) }
    Column(Modifier.padding(vertical = 5.dp)) {
        Row(verticalAlignment = Alignment.CenterVertically) {
            BasicText(label, style = Ash.section, modifier = Modifier.weight(1f))
            if (secret && value.isNotEmpty())
                BasicText(
                    if (reveal) "Hide" else "Show",
                    style = Ash.chip.copy(color = Ash.Accent),
                    modifier = Modifier.clickable { reveal = !reveal }.padding(4.dp),
                )
        }
        Spacer(Modifier.height(4.dp))
        BasicTextField(
            value, onValue,
            textStyle = Ash.choice,
            cursorBrush = SolidColor(Ash.Accent),
            singleLine = !multiline,
            visualTransformation = if (secret && !reveal) PasswordVisualTransformation() else VisualTransformation.None,
            modifier = Modifier.fillMaxWidth()
                .then(if (multiline) Modifier.heightIn(min = 88.dp, max = 176.dp) else Modifier)
                .clip(Ash.field)
                .background(Ash.PanelHigher)
                .border(1.dp, Ash.Hairline, Ash.field)
                .padding(horizontal = 13.dp, vertical = 10.dp)
                .onFocusChanged { onTyping(it.isFocused) },
        )
    }
}


/**
 * The sheet every menu lives in: a scrim over the world, one rounded card, a title, and an action on
 * the right of the title. Tapping the scrim closes it.
 */
@Composable
fun MenuSheet(title: String, onClose: () -> Unit, action: (@Composable () -> Unit)? = null,
              content: @Composable () -> Unit) {
    Box(
        Modifier.fillMaxSize().background(Ash.Scrim).clickableNoRipple(onClose).imePadding(),
        contentAlignment = Alignment.Center,
    ) {
        Column(
            Modifier.padding(18.dp).widthIn(max = 540.dp).fillMaxWidth()
                .clip(Ash.sheet)
                .background(Ash.Panel)
                .border(1.dp, Ash.Hairline, Ash.sheet)
                .clickableNoRipple {}
                .verticalScroll(rememberScrollState())
                .padding(horizontal = 22.dp, vertical = 20.dp),
        ) {
            Row(verticalAlignment = Alignment.CenterVertically) {
                BasicText(title, style = Ash.title, modifier = Modifier.weight(1f))
                if (action != null) action()
            }
            content()
            Spacer(Modifier.height(8.dp))
        }
    }
}
