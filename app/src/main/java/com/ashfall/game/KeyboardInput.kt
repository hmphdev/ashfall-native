package com.ashfall.game

import android.view.KeyEvent

/** Hardware keyboard / gamepad-dpad support (Chromebooks, emulator, Bluetooth keyboards). */
class KeyboardInput {
    sealed interface Action {
        data object Talk : Action
        data object Close : Action
        data class Choose(val index: Int) : Action
        data object Menu : Action
    }

    /** True while a text field has focus: keys go to the field, not the game. */
    @Volatile var typing = false

    var onAction: ((Action) -> Unit)? = null
    private val pressed = HashSet<Int>()

    /** Returns true when the key was consumed by the game. */
    fun handle(event: KeyEvent): Boolean {
        val code = event.keyCode
        val down = event.action == KeyEvent.ACTION_DOWN
        if (typing) {
            pressed.clear()
            return false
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
        val ACTION_KEYS = setOf(
            KeyEvent.KEYCODE_E, KeyEvent.KEYCODE_ESCAPE, KeyEvent.KEYCODE_BUTTON_A, KeyEvent.KEYCODE_BUTTON_B,
            KeyEvent.KEYCODE_TAB, KeyEvent.KEYCODE_BUTTON_START, KeyEvent.KEYCODE_M,
        ) + (KeyEvent.KEYCODE_1..KeyEvent.KEYCODE_9)
    }
}
