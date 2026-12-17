package com.ashfall.game

import android.os.Bundle
import android.view.WindowManager
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.compose.foundation.horizontalScroll
import androidx.compose.foundation.rememberScrollState
import androidx.compose.foundation.layout.*
import androidx.compose.runtime.*
import androidx.compose.runtime.saveable.rememberSaveable
import androidx.compose.ui.Alignment
import androidx.compose.ui.Modifier
import androidx.compose.ui.unit.dp
import androidx.compose.ui.viewinterop.AndroidView
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.WindowInsetsControllerCompat
import com.ashfall.game.ui.Chip
import com.ashfall.game.ui.LoadingVeil
import com.ashfall.game.ui.LookPad
import com.ashfall.game.ui.MovePad
import com.ashfall.game.ui.StickState

// Absolute world coordinates (not offsets from spawn). Native review, seed 12345.
internal enum class WoodlandStop(val label: String, val x: Float, val z: Float, val yaw: Float, val pitch: Float) {
    TRAIL("Trail", -8056.481f, -3331.590f, -1.3122f, .025f),
    FLOOR("Forest floor", -8044.251f, -3322.234f, 0f, -.55f),
    STONE("Boulder", -8062.656f, -3320.652f, 0f, -.26f),
    WOOD("Deadwood", -8059.521f, -3325.851f, 0f, -.43f),
    OAKS("Oaks", -8056.481f, -3245.590f, 0f, 0f);
}

/** Runs in :woodland. No save, campaign, provider, or settings store is opened in this process. */
class WoodlandWalkActivity : ComponentActivity() {
    private lateinit var surface: GameSurfaceView

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        WindowCompat.setDecorFitsSystemWindows(window, false)
        WindowCompat.getInsetsController(window, window.decorView).apply {
            hide(WindowInsetsCompat.Type.systemBars())
            systemBarsBehavior = WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
        }
        NativeEngine.setCacheDirectory(cacheDir.absolutePath)
        NativeEngine.setAssetManager(applicationContext.assets)
        NativeEngine.preload()
        NativeEngine.startSeed(12345)
        NativeEngine.setGraphics(Quality.BALANCED.settings.toNative())
        NativeEngine.setWeather(Weather.CLEAR.ordinal)
        NativeEngine.setDebugFlags(0)
        NativeEngine.setSoundEnabled(false)
        surface = GameSurfaceView(this).apply { applyGraphics(Quality.BALANCED.settings) }
        setContent {
            val stick = remember { StickState() }
            var stop by rememberSaveable { mutableIntStateOf(0) }
            var ready by remember { mutableStateOf(false) }
            LaunchedEffect(stop) {
                ready = false
                val view = WoodlandStop.entries[stop]
                NativeEngine.setWorldTime(12f)
                NativeEngine.restoreView(view.x, view.z, view.yaw, view.pitch)
                while (true) withFrameNanos {
                    ready = NativeEngine.stateFlags() and NativeEngine.FLAG_READY != 0
                    NativeEngine.setMove(if (ready) stick.x else 0f, if (ready) stick.y else 0f)
                }
            }
            Box(Modifier.fillMaxSize()) {
                AndroidView(factory = { surface }, modifier = Modifier.fillMaxSize())
                if (ready) Row(Modifier.fillMaxSize()) {
                    MovePad(stick, Modifier.weight(.42f).fillMaxHeight())
                    LookPad(Modifier.weight(.58f).fillMaxHeight())
                }
                LoadingVeil(!ready, "OPENING THE WOODLAND TRAIL")
                Row(Modifier.align(Alignment.TopCenter).safeDrawingPadding().horizontalScroll(rememberScrollState()).padding(8.dp),
                    horizontalArrangement = Arrangement.spacedBy(4.dp)) {
                    WoodlandStop.entries.forEachIndexed { i, view ->
                        Chip(view.label, accent = stop == i, enabled = ready) { stop = i }
                    }
                    Chip(if (intent.action == android.content.Intent.ACTION_MAIN) "Exit" else "Return",
                        onClick = { finish() })
                }
            }
        }
    }
    override fun onResume() { super.onResume(); NativeEngine.setPaused(false); surface.onResume() }
    override fun onPause() {
        NativeEngine.setMove(0f, 0f); NativeEngine.setPaused(true); surface.onPause(); super.onPause()
    }
    override fun onDestroy() {
        super.onDestroy()
        // This private process owns a second copy of the world and GPU resources. Release it on exit;
        // Android's activity stack brings the untouched game back even if it was reclaimed for memory.
        if (isFinishing) android.os.Process.killProcess(android.os.Process.myPid())
    }
}
