package com.ashfall.game

import android.os.Bundle
import android.view.KeyEvent
import android.view.WindowManager
import androidx.activity.ComponentActivity
import androidx.activity.compose.setContent
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.WindowInsetsControllerCompat
import com.ashfall.game.game.SaveState
import com.ashfall.game.game.SaveStore
import com.ashfall.game.ui.GameScreen

class MainActivity : ComponentActivity() {
    private lateinit var surface: GameSurfaceView
    private val keyboard = KeyboardInput()

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        WindowCompat.setDecorFitsSystemWindows(window, false)
        WindowCompat.getInsetsController(window, window.decorView).apply {
            hide(WindowInsetsCompat.Type.systemBars())
            systemBarsBehavior = WindowInsetsControllerCompat.BEHAVIOR_SHOW_TRANSIENT_BARS_BY_SWIPE
        }

        NativeEngine.setAssetManager(applicationContext.assets)
        NativeEngine.preload()  // read the packs while Compose builds the UI
        val prefs = GamePrefs(this)
        // the world: the saved one (seed and where you stood), or a brand new one
        val saves = SaveStore(this)
        val save = saves.load() ?: SaveState.newWorld().also { saves.save(it) }
        NativeEngine.setSeed(save.seed)
        NativeEngine.setWorldTime(save.clock)
        if (save.hasPose && savedInstanceState == null) NativeEngine.restorePose(save.x, save.z, save.yaw)
        NativeEngine.setProgress(save.embers, save.beacon)
        surface = GameSurfaceView(this, msaaSamples = prefs.surfaceSamples)
        setContent { GameScreen(surface, prefs, keyboard, saves, save) }
    }

    override fun onResume() {
        super.onResume()
        surface.onResume()
        NativeEngine.setPaused(false)
    }

    override fun onPause() {
        NativeEngine.setPaused(true)
        NativeEngine.setMove(0f, 0f)
        keyboard.clear()
        surface.onPause()
        super.onPause()
    }

    override fun dispatchKeyEvent(event: KeyEvent): Boolean =
        keyboard.handle(event) || super.dispatchKeyEvent(event)
}
