package com.ashfall.game

import android.view.KeyEvent
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.setValue

/** Hardware keyboard / gamepad-dpad support (Chromebooks, emulator, Bluetooth keyboards). */
class KeyboardInput {
    sealed interface Action {
        data object Talk : Action
        data object Close : Action
        data class Choose(val index: Int) : Action
        data object Menu : Action
        data object Blade : Action
        data object ToggleSword : Action
        data object Dodge : Action
        data class Guard(val held: Boolean) : Action
    }

    /** True while a text field has focus: keys go to the field, not the game. */
    @Volatile var typing = false
        set(value) {
            field = value
            if (value) clear()
        }

    var onAction: ((Action) -> Unit)? = null
    var combatEnabled: (() -> Boolean)? = null
    private val pressed = HashSet<Int>()
    private val guardKeys = HashSet<Int>()

    /** Returns true when the key was consumed by the game. */
    fun handle(event: KeyEvent): Boolean {
        val code = event.keyCode
        val down = event.action == KeyEvent.ACTION_DOWN
        if (typing) return false
        if ((code in GUARD_KEYS || code in COMBAT_ACTION_KEYS) && combatEnabled?.invoke() != true) {
            clearGuard()
            return false
        }
        if (code in GUARD_KEYS) {
            val wasHeld = guardKeys.isNotEmpty()
            if (down && event.repeatCount == 0) guardKeys.add(code)
            if (event.action == KeyEvent.ACTION_UP) guardKeys.remove(code)
            val held = guardKeys.isNotEmpty()
            if (wasHeld != held) onAction?.invoke(Action.Guard(held))
            return true
        }
        if (code == KeyEvent.KEYCODE_SHIFT_LEFT || code == KeyEvent.KEYCODE_SHIFT_RIGHT || code == KeyEvent.KEYCODE_BUTTON_L1) {
            sprint = down
            return true
        }
        if (code in MOVE_KEYS) {
            if (down) pressed.add(code) else if (event.action == KeyEvent.ACTION_UP) pressed.remove(code)
            return true
        }
        if (!down || event.repeatCount > 0) return code in ACTION_KEYS
        when (code) {
            KeyEvent.KEYCODE_E, KeyEvent.KEYCODE_BUTTON_A -> onAction?.invoke(Action.Talk)
            KeyEvent.KEYCODE_ESCAPE, KeyEvent.KEYCODE_BUTTON_B -> onAction?.invoke(Action.Close)
            KeyEvent.KEYCODE_TAB, KeyEvent.KEYCODE_BUTTON_START, KeyEvent.KEYCODE_M -> onAction?.invoke(Action.Menu)
            KeyEvent.KEYCODE_J, KeyEvent.KEYCODE_BUTTON_X -> onAction?.invoke(Action.Blade)
            KeyEvent.KEYCODE_R, KeyEvent.KEYCODE_BUTTON_SELECT -> onAction?.invoke(Action.ToggleSword)
            KeyEvent.KEYCODE_SPACE, KeyEvent.KEYCODE_BUTTON_Y -> onAction?.invoke(Action.Dodge)
            in KeyEvent.KEYCODE_1..KeyEvent.KEYCODE_9 -> onAction?.invoke(Action.Choose(code - KeyEvent.KEYCODE_1))
            else -> return false
        }
        return true
    }

    @Volatile var sprint = false
        private set

    fun clear() {
        pressed.clear()
        sprint = false
        clearGuard()
    }

    fun clearGuard() {
        if (guardKeys.isNotEmpty()) {
            guardKeys.clear()
            onAction?.invoke(Action.Guard(false))
        }
    }

    /** Movement axes in -1..1 (x = strafe right, y = forward). */
    fun axisX(): Float = (if (isDown(KeyEvent.KEYCODE_D, KeyEvent.KEYCODE_DPAD_RIGHT)) 1f else 0f) -
        (if (isDown(KeyEvent.KEYCODE_A, KeyEvent.KEYCODE_DPAD_LEFT)) 1f else 0f)

    fun axisY(): Float = (if (isDown(KeyEvent.KEYCODE_W, KeyEvent.KEYCODE_DPAD_UP)) 1f else 0f) -
        (if (isDown(KeyEvent.KEYCODE_S, KeyEvent.KEYCODE_DPAD_DOWN)) 1f else 0f)

    private fun isDown(a: Int, b: Int) = a in pressed || b in pressed

    private companion object {
        val MOVE_KEYS = setOf(
            KeyEvent.KEYCODE_W, KeyEvent.KEYCODE_A, KeyEvent.KEYCODE_S, KeyEvent.KEYCODE_D,
            KeyEvent.KEYCODE_DPAD_UP, KeyEvent.KEYCODE_DPAD_DOWN, KeyEvent.KEYCODE_DPAD_LEFT, KeyEvent.KEYCODE_DPAD_RIGHT,
        )
        val GUARD_KEYS = setOf(KeyEvent.KEYCODE_K, KeyEvent.KEYCODE_BUTTON_R1)
        val COMBAT_ACTION_KEYS = setOf(
            KeyEvent.KEYCODE_J, KeyEvent.KEYCODE_BUTTON_X, KeyEvent.KEYCODE_SPACE, KeyEvent.KEYCODE_BUTTON_Y,
            KeyEvent.KEYCODE_R, KeyEvent.KEYCODE_BUTTON_SELECT,
        )
        val ACTION_KEYS = setOf(
            KeyEvent.KEYCODE_E, KeyEvent.KEYCODE_ESCAPE, KeyEvent.KEYCODE_BUTTON_A, KeyEvent.KEYCODE_BUTTON_B,
            KeyEvent.KEYCODE_TAB, KeyEvent.KEYCODE_BUTTON_START, KeyEvent.KEYCODE_M,
        ) + (KeyEvent.KEYCODE_1..KeyEvent.KEYCODE_9) + COMBAT_ACTION_KEYS
    }
}

/** Releases combat input when play is interrupted; touch and hardware holds are independent. */
class CombatInput {
    var active by mutableStateOf(false)
        private set
    private var resumed = false
    private var focused = false
    private var uiPaused = false
    private var touchGuard = false
    private var keyGuard = false
    private var blocking = false

    fun updateResumed(resumed: Boolean) {
        this.resumed = resumed
        syncActive()
        NativeEngine.setPaused(!resumed || uiPaused)
    }

    fun updateUiPaused(paused: Boolean) {
        uiPaused = paused
        syncActive()
        NativeEngine.setPaused(!resumed || uiPaused)
    }

    fun updateFocus(focused: Boolean) {
        this.focused = focused
        syncActive()
    }

    private fun syncActive() {
        active = resumed && focused && !uiPaused
        if (!active) releaseGuard()
    }

    fun holdGuard(held: Boolean, touch: Boolean) {
        if (touch) touchGuard = held && active else keyGuard = held && active
        syncGuard()
    }

    fun releaseGuard() {
        touchGuard = false
        keyGuard = false
        syncGuard()
    }

    private fun syncGuard() {
        val held = touchGuard || keyGuard
        if (held == blocking) return
        blocking = held
        NativeEngine.setCombatBlock(held)
    }
}
