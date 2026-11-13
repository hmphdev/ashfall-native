package com.ashfall.game.ui

import androidx.compose.foundation.shape.RoundedCornerShape
import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.dp
import androidx.compose.ui.unit.em
import androidx.compose.ui.unit.sp

/**
 * The whole UI in one object.
 *
 * Rules the screens follow: near-black translucent glass over the live world, one warm accent
 * (the ember) reserved for anything you can act on, system sans at sentence case with tight
 * tracking, generous rounded corners, and hairline separators instead of boxes. Nothing competes
 * with the world behind it.
 */
object Ash {
    // ---- surfaces -------------------------------------------------------------
    /** The darkest layer: full-bleed scrims and the loading veil. */
    val Ink = Color(0xFF07080A)
    /** Primary text, Apple's off-white rather than pure white. */
    val Paper = Color(0xFFF5F5F7)
    /** Secondary text and quiet icons. */
    val Muted = Color(0xFFA1A1A6)
    /** Tertiary text: hints, disabled, version lines. */
    val Faint = Color(0xFF6E6E73)

    /** The one saturated colour in the UI. Anything you can press or that matters is this. */
    val Accent = Color(0xFFFF9F0A)
    /** Destructive confirmations. */
    val Danger = Color(0xFFFF453A)
    /** The ember's own glow, for the world-facing bits (compass marks, toasts). */
    val Ember = Color(0xFFFF9A3C)

    /** Text on top of [Accent]. */
    val onAccent = Color(0xFF1A1206)
    val onAccentQuiet = Color(0x991A1206)

    /** The sheet material: dark, translucent, just enough to read over a bright sky. */
    val Panel = Color(0xD2101014)
    /** A raised surface inside a sheet: a row, a field, a group. */
    val PanelHigh = Color(0x12FFFFFF)
    val PanelHigher = Color(0x1FFFFFFF)

    /** Behind a modal sheet. */
    val Scrim = Color(0x99000000)
    /** HUD chips sitting on the world. */
    val Glass = Color(0x59000000)
    /** HUD chip stroke. */
    val GlassStroke = Color(0x1FFFFFFF)

    /** 1dp separators and card borders. */
    val Hairline = Color(0x14FFFFFF)
    /** Drop shadow under text that sits on the world. */
    val Shadow = Color(0x99000000)

    // ---- shapes ---------------------------------------------------------------
    val pill = RoundedCornerShape(percent = 50)
    val card = RoundedCornerShape(22.dp)
    val field = RoundedCornerShape(14.dp)
    val chipShape = RoundedCornerShape(11.dp)
    val sheet = RoundedCornerShape(28.dp)

    // ---- type -----------------------------------------------------------------
    // Sans, sentence case, tight tracking. The serif and the wide letter spacing are gone:
    // they read as "fantasy game", this reads as a system you already know.
    val hero = TextStyle(
        color = Paper, fontFamily = FontFamily.SansSerif, fontSize = 46.sp,
        fontWeight = FontWeight.SemiBold, letterSpacing = (-0.035).em, lineHeight = 48.sp,
    )
    val heroSmall = hero.copy(fontSize = 34.sp, lineHeight = 38.sp)

    /** Sheet and card titles. */
    val title = TextStyle(
        color = Paper, fontFamily = FontFamily.SansSerif, fontSize = 22.sp,
        fontWeight = FontWeight.SemiBold, letterSpacing = (-0.02).em,
    )
    val alertTitle = TextStyle(
        color = Paper, fontFamily = FontFamily.SansSerif, fontSize = 19.sp,
        fontWeight = FontWeight.SemiBold, letterSpacing = (-0.015).em,
    )

    /** The kicker over the wordmark, and section headers in lists. */
    val kicker = TextStyle(
        color = Accent, fontFamily = FontFamily.SansSerif, fontSize = 11.sp,
        fontWeight = FontWeight.SemiBold, letterSpacing = 0.1.em,
    )
    /** A grey version of [kicker] for headers that shouldn't glow. */
    val section = TextStyle(
        color = Faint, fontFamily = FontFamily.SansSerif, fontSize = 11.sp,
        fontWeight = FontWeight.SemiBold, letterSpacing = 0.08.em,
    )

    /** The subtitle under a wordmark. */
    val tagline = TextStyle(color = Muted, fontFamily = FontFamily.SansSerif, fontSize = 15.sp, lineHeight = 22.sp)

    /** A list row's label. */
    val action = TextStyle(color = Paper, fontFamily = FontFamily.SansSerif, fontSize = 16.sp, letterSpacing = (-0.01).em)
    /** A row's value, a hint, a body line. */
    val choice = TextStyle(color = Paper, fontFamily = FontFamily.SansSerif, fontSize = 14.sp, lineHeight = 20.sp)
    /** Captions, footnotes, the small print under an option. */
    val chip = TextStyle(color = Muted, fontFamily = FontFamily.SansSerif, fontSize = 12.sp, lineHeight = 17.sp)
    val footnote = TextStyle(color = Faint, fontFamily = FontFamily.SansSerif, fontSize = 11.sp, lineHeight = 15.sp)
    /** A number that matters: fps, GPU time, counts. */
    val stat = TextStyle(color = Paper, fontFamily = FontFamily.SansSerif, fontSize = 13.sp, fontWeight = FontWeight.Medium)

    /** Someone's name. */
    val speaker = TextStyle(
        color = Accent, fontFamily = FontFamily.SansSerif, fontSize = 11.sp,
        fontWeight = FontWeight.SemiBold, letterSpacing = 0.06.em,
    )
    /** What they said. */
    val dialogue = TextStyle(color = Paper, fontFamily = FontFamily.SansSerif, fontSize = 16.sp, lineHeight = 24.sp)

    /** Labels inside an accent-filled pill. */
    val prominent = TextStyle(
        color = onAccent, fontFamily = FontFamily.SansSerif, fontSize = 17.sp,
        fontWeight = FontWeight.SemiBold, letterSpacing = (-0.01).em,
    )
    val prominentNote = TextStyle(color = onAccentQuiet, fontFamily = FontFamily.SansSerif, fontSize = 12.sp)

    /** Labels inside a quiet pill. */
    val button = TextStyle(
        color = Paper, fontFamily = FontFamily.SansSerif, fontSize = 15.sp,
        fontWeight = FontWeight.Medium, letterSpacing = (-0.005).em,
    )

    /** HUD micro-labels: MAP, the place name, the clock. */
    val caption = TextStyle(
        color = Paper, fontFamily = FontFamily.SansSerif, fontSize = 11.sp,
        fontWeight = FontWeight.Medium, letterSpacing = 0.04.em,
    )
}
