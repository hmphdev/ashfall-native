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

        NativeEngine.setCacheDirectory(cacheDir.absolutePath)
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
        val save = saves.load() ?: when (packageName) {
            // The side-by-side art previews start at the trees used for the paired captures.
            "com.ashfall.game.trailpreview" -> SaveState(seed = 12345, x = -8056.481f, z = -3331.590f, yaw = -1.3122f, clock = 12f)
            "com.ashfall.game.pinepreview" -> SaveState(seed = 12345, x = -8057.0f, z = -3332.0f, yaw = -2.75f, clock = 12f)
            "com.ashfall.game.rockpreview" -> SaveState(seed = 12345, x = -8062.4f, z = -3329.2f, yaw = 3.08f, clock = 12f)
            "com.ashfall.game.grasspreview", "com.ashfall.game.vergepreview" -> {
                prefs.graphics = Quality.BALANCED.settings
                prefs.weather = Weather.CLEAR
                SaveState(seed = 12345, x = -8056.481f, z = -3331.590f, yaw = -1.3122f, clock = 12f)
            }
            "com.ashfall.game.understorypreview" -> {
                prefs.graphics = Quality.BALANCED.settings
                prefs.weather = Weather.CLEAR
                SaveState(seed = 12345, x = -8071f, z = -3324f, yaw = -1.5707963f, clock = 12f)
            }
            "com.ashfall.game.treelodpreview" -> {
                // No phone yaw was reported. Start a fresh save facing the first A/B heading (north).
                prefs.graphics = Quality.BALANCED.settings
                prefs.weather = Weather.CLEAR
                SaveState(seed = 12345, x = -8071f, z = -3324f, yaw = 0f, clock = 12f)
            }
            else -> SaveState.newWorld()
        }.also { saves.save(it) }
        val newEngine = NativeEngine.seed() == 0 // Android can reclaim the game while the isolated walk is open.
        NativeEngine.startSeed(save.seed)
        NativeEngine.setWorldTime(save.clock)
        if (save.hasPose && (savedInstanceState == null || newEngine)) NativeEngine.restorePose(save.x, save.z, save.yaw)
        surface = GameSurfaceView(this, msaaSamples = prefs.surfaceSamples)
        setContent { GameScreen(surface, prefs, keyboard, combatInput, saves, save) }
    }

    override fun onResume() {
        super.onResume()
        combatInput.updateFocus(hasWindowFocus())
        combatInput.updateResumed(true)
        NativeEngine.setPaused(false)
        surface.onResume()
    }

    override fun onPause() {
        combatInput.updateResumed(false)
        NativeEngine.setMove(0f, 0f)
        keyboard.clear()
        NativeEngine.setPaused(true)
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
