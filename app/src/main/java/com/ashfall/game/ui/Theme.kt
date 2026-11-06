package com.ashfall.game.ui

import androidx.compose.ui.graphics.Color
import androidx.compose.ui.text.TextStyle
import androidx.compose.ui.text.font.FontFamily
import androidx.compose.ui.text.font.FontWeight
import androidx.compose.ui.unit.em
import androidx.compose.ui.unit.sp

// Palette from the web spike's CSS variables.
object Ash {
    val Ink = Color(0xFF0B0C0E)
    val Paper = Color(0xFFE9E1D3)
    val Accent = Color(0xFFC9A36A)
    val Muted = Color(0xFF9B9386)
    val Panel = Color(0xED0C0E11)
    val Shadow = Color(0x99000000)

    // Title screen: a quiet, translucent surface in front of the live world.
    val Ember = Color(0xFFFF9A3C)
    val Hairline = Color(0x24FFFFFF)

    val title = TextStyle(color = Paper, fontFamily = FontFamily.Serif, fontSize = 17.sp, letterSpacing = 0.22.em)
    val hero = TextStyle(color = Paper, fontFamily = FontFamily.Serif, fontSize = 52.sp, letterSpacing = 0.14.em)
    val kicker = TextStyle(color = Accent, fontFamily = FontFamily.SansSerif, fontSize = 11.sp,
        fontWeight = FontWeight.SemiBold, letterSpacing = 0.26.em)
    val tagline = TextStyle(color = Paper.copy(alpha = 0.74f), fontFamily = FontFamily.SansSerif, fontSize = 15.sp, lineHeight = 21.sp)
    val prominent = TextStyle(color = Color(0xFF191308), fontFamily = FontFamily.SansSerif, fontSize = 17.sp,
        fontWeight = FontWeight.SemiBold, letterSpacing = (-0.01).em)
    val prominentNote = TextStyle(color = Color(0x99191308), fontFamily = FontFamily.SansSerif, fontSize = 12.sp)
    val action = TextStyle(color = Paper, fontFamily = FontFamily.SansSerif, fontSize = 16.sp,
        fontWeight = FontWeight.Medium, letterSpacing = 0.0.em)
    val footnote = TextStyle(color = Paper.copy(alpha = 0.5f), fontFamily = FontFamily.SansSerif, fontSize = 12.sp)
    val alertTitle = TextStyle(color = Paper, fontFamily = FontFamily.SansSerif, fontSize = 19.sp,
        fontWeight = FontWeight.SemiBold, letterSpacing = (-0.01).em)
    val caption = TextStyle(color = Paper, fontSize = 9.sp, letterSpacing = 0.28.em)
    val chip = TextStyle(color = Muted, fontSize = 10.sp, letterSpacing = 0.04.em)
    val speaker = TextStyle(color = Accent, fontSize = 10.sp, fontWeight = FontWeight.SemiBold, letterSpacing = 0.2.em)
    val dialogue = TextStyle(color = Paper, fontFamily = FontFamily.Serif, fontSize = 17.sp, lineHeight = 26.sp)
    val choice = TextStyle(color = Paper, fontSize = 13.sp, fontWeight = FontWeight.Medium, letterSpacing = 0.02.em)
    val button = TextStyle(color = Color(0xFF17120C), fontSize = 14.sp, fontWeight = FontWeight.SemiBold, letterSpacing = 0.08.em)
}
