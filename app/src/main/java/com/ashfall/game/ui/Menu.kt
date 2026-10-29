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
import androidx.compose.ui.focus.onFocusChanged
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.SolidColor
import androidx.compose.ui.text.input.PasswordVisualTransformation
import androidx.compose.ui.text.input.VisualTransformation
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.sp
import com.ashfall.game.Biome
import com.ashfall.game.Quality
import com.ashfall.game.Weather
import com.ashfall.game.llm.EnvImport
import com.ashfall.game.llm.LlmConfig
import com.ashfall.game.llm.LlmRouter
import com.ashfall.game.llm.ProviderSettings
import kotlinx.coroutines.launch

data class MenuState(
    val biome: Biome, val weather: Weather, val sound: Boolean, val quality: Quality, val showFps: Boolean,
    val storyTitle: String?, val aiLabel: String,
)

class MenuActions(
    val resume: () -> Unit,
    val travel: (Biome) -> Unit,
    val weather: () -> Unit,
    val sound: () -> Unit,
    val quality: () -> Unit,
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
        Section("TRAVEL")
        FlowRow(horizontalArrangement = Arrangement.spacedBy(7.dp), verticalArrangement = Arrangement.spacedBy(7.dp)) {
            for (b in Biome.entries) Chip(b.title, accent = b == s.biome) { a.travel(b) }
        }
        Section("WORLD")
        Setting("Weather", s.weather.label(s.biome).removePrefix("WEATHER: "), a.weather)
        Setting("Sound", if (s.sound) "On" else "Off", a.sound)
        Section("GRAPHICS")
        Setting("Quality", s.quality.label, a.quality)
        Setting("FPS counter", if (s.showFps) "Shown" else "Hidden", a.fps)
        Setting("Perf report", "Run ›", a.perfReport)
        Section("STORY")
        Setting("AI providers", s.aiLabel, a.ai)
        Setting(
            if (confirmNew) "Tap again: forget this story?" else "New story",
            s.storyTitle ?: "—",
        ) { if (confirmNew) a.newStory() else confirmNew = true }
        Spacer(Modifier.height(16.dp))
        Row { Spacer(Modifier.weight(1f)); Chip("RESUME  ›", accent = true, onClick = a.resume) }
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
