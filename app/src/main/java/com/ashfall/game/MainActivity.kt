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
    private val combatInput = CombatInput()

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
        // A sample count that isn't the preset's is an MSAA probe, which only lives across its own
        // recreate(). On a cold start it's a leftover (or a value saved before FXAA replaced surface
        // MSAA), and it left the window multisampled for nothing: the scene is drawn offscreen.
        if (savedInstanceState == null && prefs.surfaceSamples != prefs.quality.msaaSamples)
            prefs.surfaceSamples = prefs.quality.msaaSamples
        // the world: the saved one (seed and where you stood), or a brand new one
        val saves = SaveStore(this)
        val save = saves.load() ?: SaveState.newWorld().also { saves.save(it) }
        NativeEngine.setSeed(save.seed)
        NativeEngine.setWorldTime(save.clock)
        if (save.hasPose && savedInstanceState == null) NativeEngine.restorePose(save.x, save.z, save.yaw)
        NativeEngine.setProgress(save.embers, save.beacon)
        surface = GameSurfaceView(this, msaaSamples = prefs.surfaceSamples)
        setContent { GameScreen(surface, prefs, keyboard, combatInput, saves, save) }
    }

    override fun onResume() {
        super.onResume()
        combatInput.updateFocus(hasWindowFocus())
        combatInput.updateResumed(true)
        surface.onResume()
    }

    override fun onPause() {
        combatInput.updateResumed(false)
        NativeEngine.setMove(0f, 0f)
        keyboard.clear()
        surface.onPause()
        super.onPause()
    }

    override fun onWindowFocusChanged(hasFocus: Boolean) {
        super.onWindowFocusChanged(hasFocus)
        combatInput.updateFocus(hasFocus)
        if (!hasFocus) keyboard.clearGuard()
    }

    override fun dispatchKeyEvent(event: KeyEvent): Boolean =
        keyboard.handle(event) || super.dispatchKeyEvent(event)
}
