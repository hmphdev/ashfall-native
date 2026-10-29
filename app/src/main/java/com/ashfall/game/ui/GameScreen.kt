package com.ashfall.game.ui

import android.app.Activity
import androidx.activity.compose.BackHandler
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.foundation.background
import androidx.compose.foundation.clickable
import androidx.compose.foundation.layout.Box
import androidx.compose.foundation.layout.Column
import androidx.compose.foundation.layout.Row
import androidx.compose.foundation.layout.Spacer
import androidx.compose.foundation.layout.WindowInsets
import androidx.compose.foundation.layout.displayCutout
import androidx.compose.foundation.layout.fillMaxHeight
import androidx.compose.foundation.layout.fillMaxSize
import androidx.compose.foundation.layout.height
import androidx.compose.foundation.layout.imePadding
import androidx.compose.foundation.layout.padding
import androidx.compose.foundation.layout.windowInsetsPadding
import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.foundation.text.BasicText
import androidx.compose.runtime.Composable
import androidx.compose.runtime.DisposableEffect
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableFloatStateOf
import androidx.compose.runtime.mutableIntStateOf
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.rememberCoroutineScope
import androidx.compose.runtime.rememberUpdatedState
import androidx.compose.runtime.setValue
import androidx.compose.runtime.withFrameNanos
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.graphics.Shadow
import androidx.compose.ui.hapticfeedback.HapticFeedbackType
import androidx.compose.ui.platform.LocalContext
import androidx.compose.ui.platform.LocalHapticFeedback
import androidx.compose.ui.text.style.TextAlign
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.em
import androidx.compose.ui.unit.sp
import androidx.compose.ui.viewinterop.AndroidView
import com.ashfall.game.Biome
import com.ashfall.game.GamePrefs
import com.ashfall.game.GameSurfaceView
import com.ashfall.game.KeyboardInput
import com.ashfall.game.NativeEngine
import com.ashfall.game.PerfProbe
import com.ashfall.game.PerfReport
import com.ashfall.game.Quality
import com.ashfall.game.llm.LlmRouter
import com.ashfall.game.llm.LlmStore
import com.ashfall.game.talk.CampaignStore
import com.ashfall.game.talk.CampaignWriter
import com.ashfall.game.talk.LiveContext
import com.ashfall.game.talk.TalkController
import com.ashfall.game.talk.World
import com.ashfall.game.talk.persona
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlin.math.hypot
import kotlin.math.roundToInt

@Composable
fun GameScreen(surface: GameSurfaceView, prefs: GamePrefs, keyboard: KeyboardInput) {
    val context = LocalContext.current
    val activity = context as? Activity
    val scope = rememberCoroutineScope()
    val haptics = LocalHapticFeedback.current

    // ---- settings
    var quality by remember { mutableStateOf(prefs.quality) }
    var biome by remember { mutableStateOf(prefs.biome) }
    var weather by remember { mutableStateOf(prefs.weather) }
    var sound by remember { mutableStateOf(prefs.sound) }
    var showFps by remember { mutableStateOf(prefs.showFps) }
    LaunchedEffect(weather) { NativeEngine.setWeather(weather.ordinal) }
    LaunchedEffect(sound) { NativeEngine.setSoundEnabled(sound) }
    var probe by remember {
        // a surface created with a non-preset sample count was set by an MSAA probe: keep showing it
        val s = prefs.surfaceSamples
        mutableStateOf(PerfProbe.entries.firstOrNull { it.samples == s && s != prefs.quality.msaaSamples } ?: PerfProbe.OFF)
    }

    // ---- AI + story
    val llmStore = remember { LlmStore(context) }
    var llmConfig by remember { mutableStateOf(llmStore.load()) }
    val router = remember { LlmRouter { llmConfig } }
    val talk = remember { TalkController(scope, router, CampaignStore(context)) }
    val writer = remember { CampaignWriter(router) }

    // ---- engine state
    var flags by remember { mutableIntStateOf(0) }
    var fps by remember { mutableIntStateOf(0) }
    var stamina by remember { mutableFloatStateOf(1f) }
    var talkName by remember { mutableStateOf("") }
    var notice by remember { mutableStateOf<String?>(null) }
    var reportStep by remember { mutableStateOf<String?>(null) }
    var hintVisible by remember { mutableStateOf(true) }
    var sprintOn by remember { mutableStateOf(false) }
    var menuOpen by remember { mutableStateOf(false) }
    var aiOpen by remember { mutableStateOf(false) }
    var arrival by remember { mutableStateOf<String?>(null) }
    val stick = remember { StickState() }

    val ready = flags and NativeEngine.FLAG_READY != 0
    val campaign = talk.campaign
    val inSetup = campaign == null
    val chatting = talk.open
    val paused = menuOpen || aiOpen
    LaunchedEffect(paused) { NativeEngine.setPaused(paused) }

    fun liveContext(): LiveContext {
        val rain = NativeEngine.precipitation()
        val weatherText = when {
            rain < 0.08f -> "clear"
            biome.snow -> if (rain < 0.5f) "light snow" else "heavy snow, wind"
            rain < 0.5f -> "light rain"
            else -> "heavy rain with thunder"
        }
        val moving = hypot(stick.x + keyboard.axisX(), stick.y + keyboard.axisY()) > 0.2f
        val state = when {
            sprintOn || stick.overpush || keyboard.sprint -> "out of breath, having just run up"
            moving -> "moving about close by"
            else -> "standing close by"
        }
        return LiveContext(World.place(biome), weatherText, state, metBefore = false)
    }

    fun openTalk() {
        val who = talkName
        if (talk.open || who.isEmpty() || talk.campaign == null || menuOpen || aiOpen) return
        NativeEngine.setDialogueOpen(true)
        talk.start(biome, who, liveContext())
        haptics.performHapticFeedback(HapticFeedbackType.TextHandleMove)
    }

    fun closeTalk() {
        talk.close()
        NativeEngine.setDialogueOpen(false)
        keyboard.typing = false
    }

    fun travel(b: Biome) {
        closeTalk()
        biome = b
        prefs.biome = b
        NativeEngine.setBiome(b.ordinal)
        menuOpen = false
    }

    LaunchedEffect(quality, probe) {
        prefs.quality = quality
        NativeEngine.setQuality(quality.engineLevel)
        surface.setMaxShortSide(probe.shortSide ?: quality.maxShortSide)
    }
    LaunchedEffect(probe, quality) {
        NativeEngine.setDebugFlags(probe.flags)
        val samples = probe.samples ?: quality.msaaSamples
        if (samples != prefs.surfaceSamples) {
            prefs.quality = quality
            prefs.surfaceSamples = samples
            activity?.recreate()  // the EGL config (and so MSAA) is fixed per surface
        }
    }
    LaunchedEffect(ready, biome) {
        if (ready) {
            arrival = biome.title
            delay(3200)
            arrival = null
        }
    }
    LaunchedEffect(ready, inSetup) {
        if (ready && !inSetup) {
            delay(10000)
            hintVisible = false
        }
    }
    LaunchedEffect(notice) {
        if (notice != null) {
            delay(4000)
            notice = null
        }
    }

    // Per-frame bridge: push movement and sprint, pull engine state. Slower things 4x a second.
    val currentQuality by rememberUpdatedState(quality)
    val currentProbe by rememberUpdatedState(probe)
    val currentPaused by rememberUpdatedState(paused)
    LaunchedEffect(Unit) {
        var lastStats = 0L
        var lastTalk = 0L
        var idleSince = 0L
        var slowSamples = 0
        var readySince = 0L
        while (true) {
            withFrameNanos { now ->
                val f = NativeEngine.stateFlags()
                if (f != flags) flags = f
                val blocked = reportStep != null || talk.campaign == null
                val mx = if (blocked) 0f else (stick.x + keyboard.axisX()).coerceIn(-1f, 1f)
                val my = if (blocked) 0f else (stick.y + keyboard.axisY()).coerceIn(-1f, 1f)
                NativeEngine.setMove(mx, my)
                // the RUN toggle switches itself off once you stop moving
                if (hypot(mx, my) < 0.1f) {
                    if (idleSince == 0L) idleSince = now
                    if (sprintOn && now - idleSince > 600_000_000L) sprintOn = false
                } else idleSince = 0L
                NativeEngine.setSprint(!blocked && (sprintOn || stick.overpush || keyboard.sprint))

                if (now - lastTalk > 250_000_000L) {
                    lastTalk = now
                    stamina = NativeEngine.stamina()
                    talkName = NativeEngine.talkTarget()
                    if (talk.campaign != null && f and NativeEngine.FLAG_READY != 0 && !currentPaused &&
                        talk.tick(biome, NativeEngine.nearbyPerson(), liveContext())) {
                        NativeEngine.setDialogueOpen(false)
                        keyboard.typing = false
                    }
                }
                if (now - lastStats > 500_000_000L) {
                    lastStats = now
                    val measured = NativeEngine.fps()
                    fps = measured.roundToInt()
                    if (f and NativeEngine.FLAG_READY != 0 && readySince == 0L) readySince = now
                    // one-time automatic step down if a weak GPU can't hold ~40 fps on BALANCED
                    val warmedUp = readySince != 0L && now - readySince > 6_000_000_000L
                    if (warmedUp && currentQuality == Quality.BALANCED && !prefs.autoQualityApplied &&
                        currentProbe == PerfProbe.OFF && !currentPaused) {
                        slowSamples = if (measured in 1f..40f) slowSamples + 1 else 0
                        if (slowSamples >= 6) {
                            prefs.autoQualityApplied = true
                            quality = Quality.BATTERY
                            notice = "Quality lowered for smoother play"
                        }
                    }
                }
            }
        }
    }

    DisposableEffect(keyboard) {
        keyboard.onAction = { action ->
            when (action) {
                KeyboardInput.Action.Talk -> openTalk()
                KeyboardInput.Action.Close -> when {
                    aiOpen -> aiOpen = false
                    menuOpen -> menuOpen = false
                    talk.open -> closeTalk()
                    talk.campaign != null -> menuOpen = true
                }
                KeyboardInput.Action.Menu -> if (talk.campaign != null) menuOpen = !menuOpen
                is KeyboardInput.Action.Choose -> talk.suggestions.getOrNull(action.index)?.let { talk.say(it, liveContext()) }
            }
        }
        onDispose { keyboard.onAction = null }
    }
    BackHandler(enabled = true) {
        when {
            aiOpen -> aiOpen = false
            menuOpen -> menuOpen = false
            chatting -> closeTalk()
            !inSetup -> menuOpen = true
            else -> activity?.moveTaskToBack(true)
        }
    }

    Box(Modifier.fillMaxSize().background(Ash.Ink)) {
        AndroidView(factory = { surface }, modifier = Modifier.fillMaxSize())

        // you can always walk (even mid-conversation); looking stays on the right half
        if (!inSetup && !paused) {
            Row(Modifier.fillMaxSize()) {
                MovePad(stick, Modifier.weight(0.42f).fillMaxHeight())
                LookPad(Modifier.weight(0.58f).fillMaxHeight())
            }
        }

        // the soft keyboard pushes the chat card up instead of covering it
        if (!inSetup) Box(Modifier.fillMaxSize().windowInsetsPadding(WindowInsets.displayCutout).imePadding()) {
            // top left: menu
            BasicText(
                "☰  ${campaign?.title?.uppercase() ?: "ASHFALL"}",
                style = Ash.caption.copy(color = Ash.Paper.copy(alpha = 0.8f), fontSize = 10.sp),
                modifier = Modifier.align(Alignment.TopStart).padding(start = 14.dp, top = 12.dp)
                    .background(Color(0x5508090B), RoundedCornerShape(3.dp))
                    .clickable { menuOpen = true }
                    .padding(horizontal = 10.dp, vertical = 8.dp),
            )
            // top right: fps (tap: quality, long-press: perf probes)
            if (showFps || notice != null) StatsChip(
                fps = if (showFps) fps else 0,
                quality = if (probe == PerfProbe.OFF) quality.label else "${quality.label} · ${probe.label}",
                hint = "Left side: move   Right side: look\nPush the stick far, Shift, or RUN to sprint",
                hintVisible = hintVisible && !chatting,
                notice = notice ?: reportStep,
                onTap = { quality = quality.next() },
                onLongPress = { probe = probe.next() },
                modifier = Modifier.align(Alignment.TopEnd).padding(end = 16.dp, top = 14.dp),
            )

            BarkSubtitle(talk.bark, Modifier.align(Alignment.BottomCenter).padding(bottom = if (chatting) 250.dp else 120.dp))

            if (!chatting) {
                val name = if (talkName.isEmpty()) "" else campaign?.persona(biome, talkName)?.name.orEmpty()
                TalkButton(
                    visible = talkName.isNotEmpty() && !paused,
                    label = if (name.isEmpty()) "Talk" else "Talk to $name",
                    onClick = ::openTalk,
                    modifier = Modifier.align(Alignment.BottomEnd).padding(end = 28.dp, bottom = 112.dp),
                )
                SprintButton(
                    on = sprintOn, stamina = stamina, onToggle = { sprintOn = !sprintOn },
                    modifier = Modifier.align(Alignment.BottomEnd).padding(end = 30.dp, bottom = 34.dp),
                )
            }
            ChatPanel(
                talk,
                onSend = { talk.say(it, liveContext()) },
                onLeave = ::closeTalk,
                onTyping = { keyboard.typing = it },
                modifier = Modifier.align(Alignment.BottomEnd),
            )
        }

        Reticle(near = talkName.isNotEmpty() && !chatting, hidden = chatting || inSetup || paused)
        ArrivalCard(arrival.takeIf { !inSetup && !paused }, campaign?.player?.name)

        if (inSetup && ready) SetupScreen(
            writer = writer,
            aiReady = router.hasProviders(),
            onOpenAi = { aiOpen = true },
            onTyping = { keyboard.typing = it },
            onDone = {
                keyboard.typing = false
                talk.startCampaign(it)
                hintVisible = true
            },
        )
        if (menuOpen && !aiOpen) PauseMenu(
            MenuState(biome, weather, sound, quality, showFps, campaign?.title, router.current()?.label ?: "Offline"),
            MenuActions(
                resume = { menuOpen = false },
                travel = ::travel,
                weather = { weather = weather.next(); prefs.weather = weather },
                sound = { sound = !sound; prefs.sound = sound },
                quality = { quality = quality.next() },
                fps = { showFps = !showFps; prefs.showFps = showFps },
                ai = { aiOpen = true },
                newStory = { menuOpen = false; talk.resetCampaign() },
                perfReport = {
                    menuOpen = false
                    if (ready) scope.launch {
                        reportStep = "PERF…"
                        val text = PerfReport.run(context, quality, surface::setMaxShortSide) { reportStep = it }
                        NativeEngine.setDebugFlags(probe.flags)
                        surface.setMaxShortSide(probe.shortSide ?: quality.maxShortSide)
                        reportStep = null
                        PerfReport.share(context, text)
                    }
                },
            ),
        )
        if (aiOpen) AiSettings(
            llmConfig, router,
            onChange = { llmConfig = it; llmStore.save(it) },
            onTyping = { keyboard.typing = it },
            onClose = { aiOpen = false; keyboard.typing = false },
        )
        LoadingVeil(visible = !ready, subtitle = "TRAVELLING TO ${biome.title}")
    }
}

/** The place name fades in for a few seconds when you arrive somewhere. */
@Composable
private fun ArrivalCard(title: String?, player: String?) {
    val last = remember { arrayOfNulls<String>(1) }
    if (title != null) last[0] = title
    AnimatedVisibility(title != null, enter = fadeIn(tween(700)), exit = fadeOut(tween(1100))) {
        Box(Modifier.fillMaxSize(), contentAlignment = Alignment.TopCenter) {
            Column(Modifier.padding(top = 54.dp), horizontalAlignment = Alignment.CenterHorizontally) {
                BasicText(last[0] ?: "", style = Ash.title.copy(fontSize = 24.sp, letterSpacing = 0.32.em,
                    shadow = Shadow(Ash.Shadow, blurRadius = 14f), textAlign = TextAlign.Center))
                if (!player.isNullOrBlank()) {
                    Spacer(Modifier.height(6.dp))
                    BasicText(player.uppercase(), style = Ash.caption.copy(color = Ash.Paper.copy(alpha = 0.6f),
                        shadow = Shadow(Ash.Shadow, blurRadius = 8f)))
                }
            }
        }
    }
}
