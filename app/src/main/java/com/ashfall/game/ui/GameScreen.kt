package com.ashfall.game.ui

import android.app.Activity
import androidx.activity.compose.BackHandler
import androidx.compose.animation.AnimatedVisibility
import androidx.compose.animation.core.tween
import androidx.compose.animation.fadeIn
import androidx.compose.animation.fadeOut
import androidx.compose.foundation.background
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
import androidx.compose.runtime.saveable.rememberSaveable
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
import com.ashfall.game.CombatInput
import com.ashfall.game.GamePrefs
import com.ashfall.game.GameSurfaceView
import com.ashfall.game.KeyboardInput
import com.ashfall.game.NativeEngine
import com.ashfall.game.GraphicsSettings
import com.ashfall.game.PerfProbe
import com.ashfall.game.Quality
import com.ashfall.game.PerfReport
import com.ashfall.game.llm.LlmRouter
import com.ashfall.game.llm.LlmStore
import com.ashfall.game.talk.CampaignStore
import com.ashfall.game.talk.CampaignWriter
import com.ashfall.game.talk.LiveContext
import com.ashfall.game.game.Compass
import com.ashfall.game.game.Landmarks
import com.ashfall.game.game.Place
import com.ashfall.game.game.Quest
import com.ashfall.game.game.SaveState
import com.ashfall.game.game.SaveStore
import com.ashfall.game.game.Site
import com.ashfall.game.game.TalkTarget
import com.ashfall.game.game.clockText
import com.ashfall.game.talk.TalkController
import kotlinx.coroutines.delay
import kotlinx.coroutines.launch
import kotlin.math.hypot
import kotlin.math.roundToInt

@Composable
fun GameScreen(surface: GameSurfaceView, prefs: GamePrefs, keyboard: KeyboardInput, combatInput: CombatInput, saves: SaveStore, initialSave: SaveState) {
    val context = LocalContext.current
    val activity = context as? Activity
    val scope = rememberCoroutineScope()
    val haptics = LocalHapticFeedback.current

    // ---- settings
    var graphics by remember { mutableStateOf(prefs.graphics) }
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
    val campaignStore = remember { CampaignStore(context) }
    val talk = remember { TalkController(scope, router, campaignStore) }
    val writer = remember { CampaignWriter(router) }

    // ---- the playthrough
    var save by remember { mutableStateOf(initialSave) }
    val landmarks = remember(save.seed) { Landmarks.parse(NativeEngine.landmarks()) }

    // ---- engine state
    var flags by remember { mutableIntStateOf(0) }
    var fps by remember { mutableIntStateOf(0) }
    var gpuMs by remember { mutableFloatStateOf(-1f) }
    var renderScale by remember { mutableFloatStateOf(1f) }
    var stamina by remember { mutableFloatStateOf(1f) }
    var combatStatus by remember { mutableIntStateOf(NativeEngine.COMBAT_NONE) }
    val combatHealth = remember { mutableFloatStateOf(1f) }
    val combatPosture = remember { mutableFloatStateOf(0f) }
    var clock by remember { mutableFloatStateOf(8f) }
    var target by remember { mutableStateOf<TalkTarget?>(null) }
    var ride by remember { mutableStateOf("") }
    var place by remember { mutableStateOf(Place("", "", "")) }
    // The pose is pulled every frame, so it stays out of Compose state: storing a fresh array each
    // frame recomposed this whole screen 60 times a second. Only what the UI shows is state: the
    // heading (read in the compass's draw pass only), a 4 m cell for the compass marks, and the
    // full pose while the map is open.
    val pose = remember { FloatArray(3) }
    val yaw = remember { mutableFloatStateOf(0f) }
    var poseCellX by remember { mutableIntStateOf(0) }
    var poseCellZ by remember { mutableIntStateOf(0) }
    var mapPose by remember { mutableStateOf(floatArrayOf(0f, 0f, 0f)) }
    var notice by remember { mutableStateOf<String?>(null) }
    var reportStep by remember { mutableStateOf<String?>(null) }
    var hintVisible by remember { mutableStateOf(true) }
    // the title card; remembered so a quality restart drops you back into the game, not the title
    var showTitle by rememberSaveable { mutableStateOf(true) }
    val titleNow by rememberUpdatedState(showTitle)
    var sprintOn by remember { mutableStateOf(false) }
    var menuOpen by remember { mutableStateOf(false) }
    var aiOpen by remember { mutableStateOf(false) }
    var graphicsOpen by remember { mutableStateOf(false) }
    var mapOpen by remember { mutableStateOf(false) }
    var arrival by remember { mutableStateOf<String?>(null) }
    var toast by remember { mutableStateOf<Pair<String, String>?>(null) }
    val stick = remember { StickState() }

    val ready = flags and NativeEngine.FLAG_READY != 0
    val campaign = talk.campaign
    val inSetup = campaign == null
    val chatting = talk.open
    val paused = menuOpen || aiOpen || mapOpen
    LaunchedEffect(paused) { combatInput.updateUiPaused(paused) }

    fun combatAllowed(): Boolean = combatInput.active && flags and NativeEngine.FLAG_READY != 0 &&
        !showTitle && talk.campaign != null && !talk.open && !keyboard.typing &&
        !menuOpen && !aiOpen && !mapOpen && !graphicsOpen && reportStep == null

    fun combatActionAllowed(): Boolean = combatAllowed() && NativeEngine.combatStatus() != NativeEngine.COMBAT_DOWNED

    fun releaseCombatGuard() {
        keyboard.clearGuard()
        combatInput.releaseGuard()
    }

    fun blade() { if (combatActionAllowed()) NativeEngine.combatAttack() }
    fun dodge() { if (combatActionAllowed()) NativeEngine.combatDodge() }

    val showCombatHud = combatAllowed() && combatStatus != NativeEngine.COMBAT_NONE
    val showCombatButtons = combatAllowed() && combatStatus != NativeEngine.COMBAT_DOWNED
    LaunchedEffect(showCombatButtons) { if (!showCombatButtons) releaseCombatGuard() }
    LaunchedEffect(save.embers, save.beacon) { NativeEngine.setProgress(save.embers, save.beacon) }

    fun persist(s: SaveState = save) {
        val p = NativeEngine.pose()
        save = s.copy(x = p[0], z = p[1], yaw = p[2], clock = clock)
        saves.save(save)
    }

    fun beginNewStory() {
        showTitle = false
        hintVisible = true
        talk.resetCampaign()
        NativeEngine.setDialogueOpen(false)
        val fresh = SaveState.newWorld()
        saves.save(fresh)
        save = fresh
        NativeEngine.setSeed(fresh.seed)
    }

    fun liveContext(rumour: String = ""): LiveContext {
        val rain = NativeEngine.precipitation()
        val snowy = place.biome.contains("SNOW")
        val weatherText = when {
            rain < 0.08f -> "clear"
            snowy -> if (rain < 0.5f) "light snow" else "heavy snow, wind"
            rain < 0.5f -> "light rain"
            else -> "heavy rain with thunder"
        }
        val moving = hypot(stick.x + keyboard.axisX(), stick.y + keyboard.axisY()) > 0.2f
        val state = when {
            flags and NativeEngine.FLAG_SWIMMING != 0 -> "swimming in the water nearby"
            sprintOn || stick.overpush || keyboard.sprint -> "out of breath, having just run up"
            moving -> "moving about close by"
            else -> "standing close by"
        }
        val found = Quest.count(save.embers)
        val quest = when {
            save.beacon -> "the traveller relit the beacon of Ashfall with all seven embers"
            found == 0 -> "the traveller is looking for the seven lost embers and carries none yet"
            else -> "the traveller carries $found of the seven embers"
        }
        return LiveContext(weatherText, state, metBefore = false, quest = quest, rumour = rumour)
    }

    fun openTalk() {
        val who = target ?: return
        if (talk.open || talk.campaign == null || paused || NativeEngine.combatStatus() != NativeEngine.COMBAT_NONE) return
        releaseCombatGuard()
        // everyone has heard something: talking to someone tells you where the next ember lies
        val p = NativeEngine.pose()
        val next = Quest.nextRumour(landmarks, save.embers, save.revealed, p[0], p[1])
        val rumour = next?.let { Quest.rumourText(it, p[0], p[1]) }.orEmpty()
        if (next != null) {
            persist(save.copy(revealed = save.revealed or (1 shl next.biome)))
            notice = "Heard of an ember in the ${next.title.lowercase()} · marked on your compass"
        }
        NativeEngine.setDialogueOpen(true)
        talk.start(who, liveContext(rumour))
        haptics.performHapticFeedback(HapticFeedbackType.TextHandleMove)
    }

    fun closeTalk() {
        talk.close()
        NativeEngine.setDialogueOpen(false)
        keyboard.typing = false
    }

    fun lightBeacon() {
        if (save.beacon || Quest.count(save.embers) < Quest.TOTAL) return
        persist(save.copy(beacon = true))
        toast = "THE BEACON BURNS" to "Ashfall's fire is lit again. Seven embers, home."
        haptics.performHapticFeedback(HapticFeedbackType.LongPress)
    }

    fun travel(site: Site) {
        closeTalk()
        val (x, z, yaw) = arrivalNear(site)
        NativeEngine.restorePose(x, z, yaw)
        mapOpen = false
        menuOpen = false
        notice = "Travelling to ${site.name}…"
    }

    // every option goes to the engine as one set; a resolution probe overrides only the resolution
    fun applyGraphics(g: GraphicsSettings) {
        NativeEngine.setGraphics(g.toNative())
        surface.applyGraphics(g)
    }
    LaunchedEffect(graphics, probe) {
        prefs.graphics = graphics
        applyGraphics(probe.shortSide?.let { graphics.copy(resolution = it) } ?: graphics)
    }
    LaunchedEffect(probe) {
        NativeEngine.setDebugFlags(probe.flags)
        val samples = probe.samples ?: prefs.quality.msaaSamples
        if (samples != prefs.surfaceSamples) {
            prefs.surfaceSamples = samples
            activity?.recreate()  // the EGL config (and so MSAA) is fixed per surface
        }
    }
    // arriving somewhere: the place name (a village, a city) or the land itself fades in
    LaunchedEffect(place.label, ready) {
        if (ready && place.label.isNotBlank()) {
            arrival = place.label
            delay(3200)
            arrival = null
        }
    }
    LaunchedEffect(ready, inSetup, showTitle) {
        if (ready && !inSetup && !showTitle) {
            delay(10000)
            hintVisible = false
        }
    }
    LaunchedEffect(notice) {
        if (notice != null) {
            delay(4500)
            notice = null
        }
    }
    LaunchedEffect(toast) {
        if (toast != null) {
            delay(4200)
            toast = null
        }
    }
    // autosave, play time and discovering places as you walk
    LaunchedEffect(ready, inSetup) {
        while (ready && !inSetup) {
            delay(2000)
            if (paused || titleNow) continue
            val p = NativeEngine.pose()
            val found = Site.parseList(NativeEngine.structuresNear(p[0], p[1], 160f))
            var s = save.withSites(found).copy(playSeconds = save.playSeconds + 2)
            val inside = found.firstOrNull { it.name == place.name && it.kind == place.kind }
            if (inside != null && inside.id !in s.visitedIds) s = s.copy(visitedIds = s.visitedIds + inside.id)
            persist(s)
        }
    }

    // Per-frame bridge: push movement and sprint, pull engine state. Slower things 4x a second.
    val currentPaused by rememberUpdatedState(paused)
    LaunchedEffect(Unit) {
        var lastStats = 0L
        var lastTalk = 0L
        var idleSince = 0L
        while (true) {
            withFrameNanos { now ->
                val f = NativeEngine.stateFlags()
                if (f != flags) flags = f
                val status = if (f and NativeEngine.FLAG_READY != 0) NativeEngine.combatStatus() else NativeEngine.COMBAT_NONE
                combatStatus = status
                if (status != NativeEngine.COMBAT_NONE) {
                    combatHealth.floatValue = NativeEngine.combatHealth()
                    combatPosture.floatValue = NativeEngine.combatPosture()
                }
                if (!combatAllowed() || status == NativeEngine.COMBAT_DOWNED) releaseCombatGuard()
                val blocked = reportStep != null || talk.campaign == null || titleNow
                val mx = if (blocked) 0f else (stick.x + keyboard.axisX()).coerceIn(-1f, 1f)
                val my = if (blocked) 0f else (stick.y + keyboard.axisY()).coerceIn(-1f, 1f)
                NativeEngine.setMove(mx, my)
                // the RUN toggle switches itself off once you stop moving
                if (hypot(mx, my) < 0.1f) {
                    if (idleSince == 0L) idleSince = now
                    if (sprintOn && now - idleSince > 600_000_000L) sprintOn = false
                } else idleSince = 0L
                NativeEngine.setSprint(!blocked && (sprintOn || stick.overpush || keyboard.sprint))
                NativeEngine.pose().copyInto(pose)
                yaw.floatValue = pose[2]
                poseCellX = pose[0].roundToInt() / 4
                poseCellZ = pose[1].roundToInt() / 4
                if (mapOpen) mapPose = pose.copyOf()

                if (now - lastTalk > 250_000_000L) {
                    lastTalk = now
                    stamina = NativeEngine.stamina()
                    clock = NativeEngine.worldTime()
                    target = TalkTarget.parse(NativeEngine.talkTarget())
                    ride = NativeEngine.mountTarget()
                    place = Place.parse(NativeEngine.placeInfo())
                    // an ember just picked up?
                    val e = NativeEngine.embers()
                    if (e != save.embers && f and NativeEngine.FLAG_READY != 0) {
                        val new = e and save.embers.inv()
                        val title = landmarks.shrines.firstOrNull { (new shr it.biome) and 1 == 1 }?.title ?: ""
                        val n = Quest.count(e)
                        persist(save.copy(embers = e))
                        toast = "EMBER OF THE $title" to if (n >= Quest.TOTAL) "All seven! Take them home to Ashfall." else "$n of ${Quest.TOTAL} embers"
                        haptics.performHapticFeedback(HapticFeedbackType.LongPress)
                    }
                    if (talk.campaign != null && f and NativeEngine.FLAG_READY != 0 && !currentPaused && !titleNow &&
                        talk.tick(TalkTarget.parse(NativeEngine.nearbyPerson()), liveContext())) {
                        NativeEngine.setDialogueOpen(false)
                        keyboard.typing = false
                    }
                }
                if (now - lastStats > 500_000_000L) {
                    lastStats = now
                    fps = NativeEngine.fps().roundToInt()
                    gpuMs = NativeEngine.gpuMs()
                    renderScale = NativeEngine.renderScale()
                }
            }
        }
    }
    DisposableEffect(Unit) { onDispose { persist() } }

    DisposableEffect(keyboard, combatInput) {
        keyboard.combatEnabled = ::combatActionAllowed
        keyboard.onAction = { action ->
            when (action) {
                KeyboardInput.Action.Blade -> blade()
                KeyboardInput.Action.Dodge -> dodge()
                is KeyboardInput.Action.Guard -> combatInput.holdGuard(action.held && combatActionAllowed(), touch = false)
                KeyboardInput.Action.Talk -> if (!showTitle) {
                    if (flags and NativeEngine.FLAG_NEAR_BEACON != 0 && target == null) lightBeacon() else openTalk()
                }
                KeyboardInput.Action.Close -> when {
                    aiOpen -> aiOpen = false
                    graphicsOpen -> graphicsOpen = false
                    showTitle -> activity?.moveTaskToBack(true)
                    mapOpen -> mapOpen = false
                    menuOpen -> menuOpen = false
                    talk.open -> closeTalk()
                    talk.campaign != null -> menuOpen = true
                }
                KeyboardInput.Action.Menu -> if (!showTitle && talk.campaign != null) menuOpen = !menuOpen
                is KeyboardInput.Action.Choose -> if (!showTitle) {
                    talk.suggestions.getOrNull(action.index)?.let { talk.say(it, liveContext()) }
                }
            }
        }
        onDispose {
            releaseCombatGuard()
            keyboard.combatEnabled = null
            keyboard.onAction = null
        }
    }
    BackHandler(enabled = true) {
        when {
            aiOpen -> aiOpen = false
            graphicsOpen -> graphicsOpen = false
            showTitle -> activity?.moveTaskToBack(true)
            mapOpen -> mapOpen = false
            menuOpen -> menuOpen = false
            chatting -> closeTalk()
            !inSetup -> menuOpen = true
            else -> activity?.moveTaskToBack(true)
        }
    }

    // compass marks: embers you've heard of, home, places you know nearby
    val marks = remember(poseCellX, poseCellZ, save.revealed, save.embers, save.sites.size, save.beacon) {
        val (x, z) = pose[0] to pose[1]
        val out = ArrayList<CompassMark>()
        for (s in landmarks.shrines)
            if ((save.revealed shr s.biome) and 1 == 1 && (save.embers shr s.biome) and 1 == 0)
                out += CompassMark(Compass.bearing(x, z, s.x, s.z), Color(0xFFFF9A3C), big = true)
        landmarks.home?.let { h ->
            if (Compass.dist(x, z, h.x, h.z) > 60f)
                out += CompassMark(Compass.bearing(x, z, h.x, h.z), if (Quest.count(save.embers) >= Quest.TOTAL && !save.beacon) Color(0xFFFFE08A) else Color(0xFFE9E1D3), big = Quest.count(save.embers) >= Quest.TOTAL)
        }
        for (s in save.sites)
            if (Compass.dist(x, z, s.x, s.z) in 70f..900f) out += CompassMark(Compass.bearing(x, z, s.x, s.z), Color(0x99C9A36A))
        out
    }

    Box(Modifier.fillMaxSize().background(Ash.Ink)) {
        AndroidView(factory = { surface }, modifier = Modifier.fillMaxSize())

        // you can always walk (even mid-conversation); looking stays on the right half
        if (!inSetup && !paused && !showTitle) {
            Row(Modifier.fillMaxSize()) {
                MovePad(stick, Modifier.weight(0.42f).fillMaxHeight())
                LookPad(Modifier.weight(0.58f).fillMaxHeight())
            }
        }

        // the soft keyboard pushes the chat card up instead of covering it
        if (!inSetup && !showTitle) Box(Modifier.fillMaxSize().windowInsetsPadding(WindowInsets.displayCutout).imePadding()) {
            // top left: menu, then the goal
            Column(Modifier.align(Alignment.TopStart).padding(start = 14.dp, top = 12.dp)) {
                HudButton(
                    glyph = "☰",
                    label = "Menu",
                    onClick = { menuOpen = true },
                )
                Spacer(Modifier.height(12.dp))
                ObjectiveLine(Quest.count(save.embers), Quest.TOTAL, Quest.objective(save.embers, save.beacon, save.revealed))
            }
            // top centre: the compass, and where you are
            Column(Modifier.align(Alignment.TopCenter).padding(top = 12.dp), horizontalAlignment = Alignment.CenterHorizontally) {
                CompassStrip({ yaw.floatValue }, marks)
                Spacer(Modifier.height(4.dp))
                BasicText(
                    listOf(place.label.uppercase(), clockText(clock)).filter { it.isNotBlank() }.joinToString("  ·  "),
                    style = Ash.caption.copy(color = Ash.Paper.copy(alpha = 0.75f), shadow = Shadow(Ash.Shadow, blurRadius = 6f)),
                )
            }
            // top right: the map, then fps (tap: quality, long-press: perf probes), notices
            Column(Modifier.align(Alignment.TopEnd).padding(end = 16.dp, top = 12.dp), horizontalAlignment = Alignment.End) {
                HudButton(glyph = "◈", label = "Map", onClick = { mapPose = pose.copyOf(); mapOpen = true })
                Spacer(Modifier.height(12.dp))
                StatsChip(
                    fps = if (showFps) fps else 0,
                    quality = if (!showFps) "" else statsLabel(graphics, gpuMs, renderScale, probe),
                    hint = "Left side: move   Right side: look\nPush the stick far, Shift, or RUN to sprint\nTalk to people: they know where the embers are",
                    hintVisible = hintVisible && !chatting,
                    notice = notice ?: reportStep,
                    onTap = { graphics = nextPreset(graphics) },
                    onLongPress = { probe = probe.next() },
                )
            }

            val barkBottom = if (chatting) 250.dp else if (showCombatHud) 176.dp else 120.dp
            BarkSubtitle(talk.bark, Modifier.align(Alignment.BottomCenter).padding(bottom = barkBottom))

            if (showCombatHud) CombatHud(
                combatStatus, { combatHealth.floatValue }, { combatPosture.floatValue }, { stamina },
                Modifier.align(Alignment.BottomCenter).padding(bottom = 104.dp),
            )
            if (showCombatButtons) CombatButtons(
                onBlade = ::blade,
                onGuard = { combatInput.holdGuard(it && combatActionAllowed(), touch = true) },
                onDodge = ::dodge,
                modifier = Modifier.align(Alignment.BottomEnd).padding(end = 30.dp, bottom = 34.dp),
            ) {
                if (combatStatus == NativeEngine.COMBAT_NONE) SprintButton(
                    on = sprintOn, stamina = stamina, onToggle = { sprintOn = !sprintOn },
                )
            }

            if (!chatting) {
                val nearBeacon = flags and NativeEngine.FLAG_NEAR_BEACON != 0 && !save.beacon && Quest.count(save.embers) >= Quest.TOTAL
                val who = target
                TalkButton(
                    visible = (who != null || nearBeacon) && !paused && combatStatus == NativeEngine.COMBAT_NONE,
                    label = if (nearBeacon && who == null) "Light the beacon" else if (who == null) "Talk" else "Talk to ${talk.nameFor(who)}",
                    onClick = { if (nearBeacon && who == null) lightBeacon() else openTalk() },
                    modifier = Modifier.align(Alignment.BottomEnd).padding(end = 28.dp, bottom = 112.dp),
                )
                TalkButton(
                    visible = (ride.startsWith("Horse") || ride == "Riding") && !paused && combatStatus == NativeEngine.COMBAT_NONE,
                    label = if (ride == "Riding") "Dismount" else "Ride",
                    onClick = { if (NativeEngine.combatStatus() == NativeEngine.COMBAT_NONE) NativeEngine.mount() },
                    modifier = Modifier.align(Alignment.BottomEnd).padding(end = 28.dp, bottom = 178.dp),
                )
                if (!showCombatButtons && combatStatus == NativeEngine.COMBAT_NONE) SprintButton(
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

        Reticle(near = target != null && !chatting && combatStatus == NativeEngine.COMBAT_NONE,
            hidden = chatting || inSetup || paused || showTitle)
        ArrivalCard(arrival.takeIf { !inSetup && !paused && !showTitle }, null)
        Toast(if (showTitle) null else toast?.first, toast?.second)

        if (inSetup && ready && !showTitle) SetupScreen(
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
        if (menuOpen && !aiOpen && !mapOpen && !graphicsOpen) PauseMenu(
            MenuState(weather, sound, graphics.label(), showFps, campaign?.title, router.current()?.label ?: "Offline",
                journal(save, campaignStore.peopleMet())),
            MenuActions(
                resume = { menuOpen = false },
                map = { mapPose = pose.copyOf(); mapOpen = true },
                weather = { weather = weather.next(); prefs.weather = weather },
                sound = { sound = !sound; prefs.sound = sound },
                graphics = { graphicsOpen = true },
                fps = { showFps = !showFps; prefs.showFps = showFps },
                ai = { aiOpen = true },
                newStory = {
                    menuOpen = false
                    beginNewStory()
                },
                perfReport = {
                    menuOpen = false
                    if (ready) scope.launch {
                        reportStep = "PERF…"
                        val text = PerfReport.run(context, graphics, ::applyGraphics) { reportStep = it }
                        NativeEngine.setDebugFlags(probe.flags)
                        applyGraphics(probe.shortSide?.let { graphics.copy(resolution = it) } ?: graphics)
                        reportStep = null
                        PerfReport.share(context, text)
                    }
                },
            ),
        )
        if (mapOpen) MapScreen(save, landmarks, mapPose[0], mapPose[1], mapPose[2], onTravel = ::travel, onClose = { mapOpen = false })
        AnimatedVisibility(
            visible = showTitle,
            enter = fadeIn(tween(0)),
            exit = fadeOut(tween(450)),
            modifier = Modifier.fillMaxSize(),
        ) {
            TitleScreen(
                campaignTitle = campaign?.title,
                embers = Quest.count(save.embers),
                beacon = save.beacon,
                ready = ready,
                aiLabel = router.current()?.label ?: "Offline",
                quality = graphics.preset() ?: Quality.BALANCED,
                sound = sound,
                weather = weather,
                onContinue = { showTitle = false; hintVisible = true },
                onBegin = { showTitle = false; hintVisible = true },
                onNewStory = { beginNewStory() },
                onAi = { aiOpen = true },
                onGraphics = { graphicsOpen = true },
                onToggleSound = { sound = !sound; prefs.sound = sound },
                onWeather = { weather = weather.next(); prefs.weather = weather },
            )
        }
        if (graphicsOpen) GraphicsMenu(
            graphics,
            screenShort = surface.screenShortSide,
            fps = fps, gpuMs = gpuMs, renderScale = renderScale,
            onChange = { graphics = it },
            onClose = { graphicsOpen = false },
        )
        if (aiOpen) AiSettings(
            llmConfig, router,
            onChange = { llmConfig = it; llmStore.save(it) },
            onTyping = { keyboard.typing = it },
            onClose = { aiOpen = false; keyboard.typing = false },
        )
        LoadingVeil(visible = !ready && !showTitle, subtitle = if (save.hasPose || !inSetup) "THE ROAD GOES ON" else "BUILDING THE WORLD")
    }
}

/** The fps chip's text: the preset (or CUSTOM), GPU time when the driver has a timer, and the
 *  dynamic resolution's scale while it's below full. */
private fun statsLabel(g: GraphicsSettings, gpuMs: Float, scale: Float, probe: PerfProbe): String = buildList {
    add(g.label())
    if (gpuMs >= 0f) add(String.format(java.util.Locale.US, "gpu %.1f ms", gpuMs))
    if (g.dynamicFps > 0 && scale < 0.995f) add("${(scale * 100).roundToInt()}% res")
    if (probe != PerfProbe.OFF) add(probe.label)
}.joinToString(" · ")

/** Tapping the fps chip steps through the presets (from custom settings: back to the first). */
private fun nextPreset(g: GraphicsSettings): GraphicsSettings = (g.preset()?.next() ?: Quality.entries.first()).settings

/** A few lines on how the journey stands, for the pause menu. */
private fun journal(s: SaveState, peopleMet: Int): String {
    val mins = s.playSeconds / 60
    val time = if (mins < 60) "$mins min" else "${mins / 60} h ${mins % 60} min"
    return "Embers: ${Quest.count(s.embers)} of ${Quest.TOTAL}${if (s.beacon) " · the beacon burns" else ""}\n" +
        "Places found: ${s.sites.size} · visited: ${s.visitedIds.size} · people met: $peopleMet\n" +
        "World seed ${s.seed} · played $time"
}

/** The place name fades in for a few seconds when you arrive somewhere. */
@Composable
private fun ArrivalCard(title: String?, player: String?) {
    val last = remember { arrayOfNulls<String>(1) }
    if (title != null) last[0] = title
    AnimatedVisibility(title != null, enter = fadeIn(tween(700)), exit = fadeOut(tween(1100))) {
        Box(Modifier.fillMaxSize(), contentAlignment = Alignment.TopCenter) {
            Column(Modifier.padding(top = 58.dp), horizontalAlignment = Alignment.CenterHorizontally) {
                BasicText(
                    last[0] ?: "",
                    style = Ash.title.copy(fontSize = 26.sp, letterSpacing = (-0.02f).em,
                        shadow = Shadow(Ash.Shadow, blurRadius = 14f), textAlign = TextAlign.Center),
                )
                if (!player.isNullOrBlank()) {
                    Spacer(Modifier.height(6.dp))
                    BasicText(
                        player.uppercase(),
                        style = Ash.chip.copy(shadow = Shadow(Ash.Shadow, blurRadius = 8f), textAlign = TextAlign.Center),
                    )
                }
            }
        }
    }
}
