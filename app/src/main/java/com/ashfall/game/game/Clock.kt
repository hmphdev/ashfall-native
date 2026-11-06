package com.ashfall.game.game

import kotlin.math.roundToInt

/** The engine's world clock (hours, 0..24) as HH:MM. Wraps any input into a day. */
fun clockText(hours: Float): String {
    val h = (hours % 24f + 24f) % 24f
    val minutes = (h * 60f).roundToInt() % (24 * 60)
    val mm = (minutes % 60).toString().padStart(2, '0')
    val hh = (minutes / 60).toString().padStart(2, '0')
    return "$hh:$mm"
}
